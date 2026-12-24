// See base/utar.h.
#include "base/utar.h"
#include "base/ubytes.h"
#include "base/upartfile.h"
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define BLOCK 512
#define CHUNK (64u * 1024u)
// One deflated piece: matches do not cross pieces, so a bigger one is
// smaller in all -- 3% on source code, 64 KiB against this.
#define GZ_PIECE (256u * 1024u)
// A .tar.gz is inflated from memory; one bigger than this is refused.
#define TGZ_MAX (512ul * 1024 * 1024)
// A long name or a pax record past this is damage, not a name.
#define META_MAX (1024u * 1024u)

static int failf(char *err, int cap, int rc, const char *fmt, ...) {
    if (err && cap > 0) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, (size_t)cap, fmt, ap);
        va_end(ap);
    }
    return rc;
}

static int ends_with(const char *s, const char *suf) {
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && !strcasecmp(s + a - b, suf);
}

enum utar_kind utar_kind_of(const char *path) {
    if (!path) return UTAR_NONE;
    if (ends_with(path, ".tar")) return UTAR_TAR;
    if (ends_with(path, ".tar.gz") || ends_with(path, ".tgz")) return UTAR_TGZ;
    if (ends_with(path, ".gz")) return UTAR_GZ;
    return UTAR_NONE;
}

// --- the stream parser ------------------------------------------------
//
// Fed the tar stream a piece at a time, from whichever source has it. A
// header is gathered whole, then the member's data passes through to
// `on_data` (when `on_entry` asked for it) or is skipped, then the
// padding to the next 512.

enum { P_HEADER, P_DATA, P_PAD, P_META, P_DONE };

struct parser {
    int state;
    unsigned char hdr[BLOCK];
    unsigned hfill;
    unsigned long long left;
    unsigned pad;
    // An 'L' or 'K' (GNU long name, long link) or 'x' (pax) member's
    // data, gathered: it is about the member that follows.
    char *meta;
    size_t mfill;
    int meta_type;
    char *next_name, *next_link;   // heap; NULL: the header's own
    int have_size, have_mtime;
    unsigned long long next_size;
    int64_t next_mtime;
    char *name;                    // the current member's, heap
    int capture;
    // The consumer. on_entry: 0 skip the data, 1 hand it to on_data, -1
    // stop. on_other: what is not a file or a folder.
    int (*on_entry)(void *ctx, const struct utar_entry *e);
    int (*on_data)(void *ctx, const unsigned char *data, unsigned long n);
    // A captured member's last byte has gone to on_data. Non-zero stops.
    int (*on_end)(void *ctx);
    void *ctx;
    utar_entry_fn on_other;
    void *other_ctx;
    int stop;
    char *err;
    int errcap;
    int rc;
};

static void parser_free(struct parser *p) {
    if (!p) return;
    free(p->meta);
    free(p->next_name);
    free(p->next_link);
    free(p->name);
    free(p);
}

static void fail(struct parser *p, int rc, const char *why) {
    p->rc = failf(p->err, p->errcap, rc, "%s", why);
    p->state = P_DONE;
}

static unsigned long long octal(const unsigned char *p, int n) {
    // Base-256, GNU's form for a size past 8 GiB: the top bit set.
    if (p[0] & 0x80) {
        unsigned long long v = p[0] & 0x7F;
        for (int i = 1; i < n; i++) v = (v << 8) | p[i];
        return v;
    }
    unsigned long long v = 0;
    int i = 0;
    while (i < n && (p[i] == ' ' || p[i] == 0)) i++;
    for (; i < n && p[i] >= '0' && p[i] <= '7'; i++) v = v * 8 + (unsigned)(p[i] - '0');
    return v;
}

static int all_zero(const unsigned char *b) {
    for (int i = 0; i < BLOCK; i++) if (b[i]) return 0;
    return 1;
}

static unsigned pad_of(unsigned long long size) { return (unsigned)((BLOCK - size % BLOCK) % BLOCK); }

// A pax extended header: "LEN key=value\n" records. 0 out of memory.
static int pax(struct parser *p) {
    size_t i = 0;
    while (i < p->mfill) {
        size_t len = 0, j = i;
        while (j < p->mfill && j - i < 9 && p->meta[j] >= '0' && p->meta[j] <= '9')
            len = len * 10 + (size_t)(p->meta[j++] - '0');
        if (j >= p->mfill || p->meta[j] != ' ' || len <= j + 1 - i || len > p->mfill - i) return 1;
        char *kv = p->meta + j + 1, *end = p->meta + i + len;
        if (end[-1] == '\n') end--;
        char *eq = memchr(kv, '=', (size_t)(end - kv));
        if (eq) {
            size_t kl = (size_t)(eq - kv);
            char *v = strndup(eq + 1, (size_t)(end - eq - 1));
            if (!v) return 0;
            if (kl == 4 && !memcmp(kv, "path", 4)) { free(p->next_name); p->next_name = v; v = 0; }
            else if (kl == 8 && !memcmp(kv, "linkpath", 8)) { free(p->next_link); p->next_link = v; v = 0; }
            else if (kl == 4 && !memcmp(kv, "size", 4)) { p->next_size = strtoull(v, 0, 10); p->have_size = 1; }
            else if (kl == 5 && !memcmp(kv, "mtime", 5)) { p->next_mtime = strtoll(v, 0, 10); p->have_mtime = 1; }
            free(v);
        }
        i += len;
    }
    return 1;
}

static void header(struct parser *p) {
    unsigned char *h = p->hdr;
    if (all_zero(h)) { p->state = P_DONE; return; }
    unsigned long sum = 0;
    for (int i = 0; i < BLOCK; i++) sum += (i >= 148 && i < 156) ? ' ' : h[i];
    if (octal(h + 148, 8) != sum) {
        fail(p, -EINVAL, "a header's checksum does not match -- not a tar, or damaged");
        return;
    }
    int type = h[156] ? h[156] : '0';
    unsigned long long size = octal(h + 124, 12);

    if (type == 'L' || type == 'K' || type == 'x') {      // about the next member
        if (size > META_MAX) { fail(p, -EINVAL, "a member's name is too long to be one -- damaged"); return; }
        free(p->meta);
        if (!(p->meta = malloc((size_t)size + 1))) { fail(p, -ENOMEM, "out of memory"); return; }
        p->meta_type = type;
        p->mfill = 0;
        p->left = size;
        p->pad = pad_of(size);
        p->state = size ? P_META : P_HEADER;
        return;
    }
    if (type == 'g') {                      // pax global: nothing used
        p->capture = 0;
        p->left = size;
        p->pad = pad_of(size);
        p->state = size ? P_DATA : P_HEADER;
        return;
    }

    char nm[101], pre[156], ln[101], un[33], gn[33];
    memcpy(nm, h, 100); nm[100] = 0;
    memcpy(ln, h + 157, 100); ln[100] = 0;
    memcpy(un, h + 265, 32); un[32] = 0;
    memcpy(gn, h + 297, 32); gn[32] = 0;
    memcpy(pre, h + 345, 155); pre[155] = 0;
    int ustar = !memcmp(h + 257, "ustar", 5);
    if (!ustar) un[0] = gn[0] = 0;
    // The prefix is POSIX's; GNU's own magic ("ustar  ") puts dates there.
    if (!ustar || h[262]) pre[0] = 0;

    free(p->name);
    int is_dir = type == '5';
    int is_file = type == '0' || type == '7';
    const char *name = p->next_name ? p->next_name : nm, *prefix = p->next_name ? "" : pre;
    // "./a/b" is "a/b": the leading ./ GNU tar writes for `tar c .`.
    if (!prefix[0]) while (name[0] == '.' && name[1] == '/') name += 2;
    size_t nl = strlen(name);
    if (asprintf(&p->name, "%s%s%s%s", prefix, prefix[0] ? "/" : "", name,
                 is_dir && nl && name[nl - 1] != '/' ? "/" : "") < 0) {
        p->name = 0;
        fail(p, -ENOMEM, "out of memory");
        return;
    }
    char *full = p->name;
    while (full[0] == '.' && full[1] == '/') full += 2;
    if (p->have_size) size = p->next_size;
    struct utar_entry e = {
        .name = full, .size = is_file ? size : 0, .is_dir = is_dir, .type = (char)type,
        .mode = (unsigned)octal(h + 100, 8) & 07777,
        .mtime = p->have_mtime ? p->next_mtime : (int64_t)octal(h + 136, 12),
        .link = p->next_link ? p->next_link : ln,
        .uid = (unsigned)octal(h + 108, 8), .gid = (unsigned)octal(h + 116, 8),
        .uname = un, .gname = gn,
    };
    p->have_size = p->have_mtime = 0;

    p->capture = 0;
    int r = 0;
    if (full[0]) {
        if (is_dir || is_file) r = p->on_entry ? p->on_entry(p->ctx, &e) : 0;
        else if (p->on_other && p->on_other(p->other_ctx, &e)) r = -1;
    }
    free(p->next_name);
    free(p->next_link);
    p->next_name = p->next_link = 0;
    if (r < 0) { p->stop = 1; p->state = P_DONE; return; }
    p->capture = r > 0;
    // A LINK'S SIZE IS NOT DATA: old tars give the linked file's there,
    // and no writer stores bytes after one.
    p->left = is_dir || (type >= '1' && type <= '6') ? 0 : size;
    p->pad = pad_of(p->left);
    p->state = p->left ? P_DATA : P_HEADER;
    if (p->capture && !p->left && p->on_end && p->on_end(p->ctx)) { p->stop = 1; p->state = P_DONE; }
}

static void meta_done(struct parser *p) {
    p->meta[p->mfill] = 0;
    if (p->meta_type == 'x') {
        if (!pax(p)) fail(p, -ENOMEM, "out of memory");
        return;
    }
    char **to = p->meta_type == 'L' ? &p->next_name : &p->next_link;
    free(*to);
    if (!(*to = strdup(p->meta))) fail(p, -ENOMEM, "out of memory");
}

// Returns 0 to go on, 1 when the walk is over (finished, stopped, failed).
static int feed(struct parser *p, const unsigned char *d, unsigned long n) {
    while (n && p->state != P_DONE) {
        if (p->state == P_HEADER) {
            unsigned take = BLOCK - p->hfill;
            if (take > n) take = (unsigned)n;
            memcpy(p->hdr + p->hfill, d, take);
            p->hfill += take; d += take; n -= take;
            if (p->hfill == BLOCK) { p->hfill = 0; header(p); }
        } else if (p->state == P_DATA || p->state == P_META) {
            unsigned long take = p->left < n ? (unsigned long)p->left : n;
            if (p->state == P_META) {
                memcpy(p->meta + p->mfill, d, take);   // header() sized it to the member
                p->mfill += take;
            } else if (p->capture && p->on_data && p->on_data(p->ctx, d, take)) {
                p->stop = 1;
                p->state = P_DONE;
                return 1;
            }
            p->left -= take; d += take; n -= take;
            if (p->left) continue;
            int meta = p->state == P_META;
            p->state = p->pad ? P_PAD : P_HEADER;
            if (meta) meta_done(p);
            else if (p->capture && p->on_end && p->on_end(p->ctx)) { p->stop = 1; p->state = P_DONE; }
        } else if (p->state == P_PAD) {
            unsigned take = p->pad < n ? p->pad : (unsigned)n;
            p->pad -= take; d += take; n -= take;
            if (!p->pad) p->state = P_HEADER;
        }
    }
    return p->state == P_DONE;
}

// --- the sources ------------------------------------------------------

static int gz_out(void *ctx, const uint8_t *data, size_t n) {
    struct parser *p = ctx;
    return feed(p, data, (unsigned long)n) ? 1 : 0;   // non-zero stops the inflate
}

// Up to `cap` bytes, short only at the end of the input. -1 on an error.
static long fill(int fd, unsigned char *buf, unsigned long cap) {
    unsigned long got = 0;
    while (got < cap) {
        long r = read(fd, buf + got, cap - got);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return -1;
        if (!r) break;
        got += (unsigned long)r;
    }
    return (long)got;
}

// The rest of `fd` after `*buf`'s first `*n` bytes, onto it (heap, grown).
static int slurp(int fd, const char *what, unsigned char **buf, unsigned long *n, unsigned long cap,
                 char *err, int errcap) {
    for (;;) {
        if (*n == cap) {
            if (cap >= TGZ_MAX) return failf(err, errcap, -E2BIG, "%s is too big to open here", what);
            cap *= 2;
            unsigned char *b = realloc(*buf, cap);
            if (!b) return failf(err, errcap, -ENOMEM, "out of memory for %s", what);
            *buf = b;
        }
        long r = fill(fd, *buf + *n, cap - *n);
        if (r < 0) return failf(err, errcap, -EIO, "could not read %s", what);
        if (!r) return 0;
        *n += (unsigned long)r;
    }
}

// Runs the parser over the archive, whichever kind it is.
static int walk(const char *path, const struct utar_opts *o, struct parser *p) {
    if (!o && utar_kind_of(path) != UTAR_TAR && utar_kind_of(path) != UTAR_TGZ)
        return failf(p->err, p->errcap, -EINVAL, "%s is not a tar archive", path);
    if (o) { p->on_other = o->other; p->other_ctx = o->other_ctx; }
    int piped = o && o->from_fd;
    int fd = piped ? o->fd : open(path, O_RDONLY);
    if (fd < 0) return failf(p->err, p->errcap, -ENOENT, "cannot open %s", path);
    unsigned long n = 0;
    unsigned char *buf = malloc(CHUNK);
    long r = buf ? fill(fd, buf, CHUNK) : 0;
    if (!buf) p->rc = failf(p->err, p->errcap, -ENOMEM, "out of memory");
    else if (r < 0) p->rc = failf(p->err, p->errcap, -EIO, "could not read %s", path);
    else if (!r) p->rc = failf(p->err, p->errcap, -EINVAL, "%s is empty, not a tar archive", path);
    else if (r >= 2 && buf[0] == 0x1F && buf[1] == 0x8B) {
        n = (unsigned long)r;
        p->rc = slurp(fd, path, &buf, &n, CHUNK, p->err, p->errcap);
        struct uinflate_scratch *sc = p->rc ? 0 : malloc(sizeof *sc);
        size_t outlen = 0;
        int rc = p->rc ? 0 : sc ? uinflate(buf, n, UINFLATE_GZIP, sc, gz_out, p, &outlen) : -ENOMEM;
        free(sc);
        // -EIO is the parser stopping the inflate, which is not a failure.
        if (rc == -ENOMEM) p->rc = failf(p->err, p->errcap, rc, "out of memory");
        else if (rc < 0 && rc != -EIO && !p->rc)
            p->rc = failf(p->err, p->errcap, -EINVAL, "%s: %s", path, uinflate_error());
    } else {
        while (r > 0 && !feed(p, buf, (unsigned long)r)) r = fill(fd, buf, CHUNK);
        if (r < 0) p->rc = failf(p->err, p->errcap, -EIO, "could not read %s", path);
        // A PIPE IS READ TO ITS END: a tar ends in padding, and a writer
        // still sending it would be killed by SIGPIPE.
        if (piped && !p->rc && !p->stop) while (fill(fd, buf, CHUNK) > 0) {}
    }
    free(buf);
    if (!piped) close(fd);
    if (!p->rc && !p->stop && p->state != P_DONE && (p->state != P_HEADER || p->hfill))
        p->rc = failf(p->err, p->errcap, -EINVAL, "%s ends in the middle of a member", path);
    return p->rc;
}

// A lone .gz as the one member it holds: the file's name without the .gz
// (heap), its size the trailer's ISIZE (the length mod 2^32, which is
// what gzip -l shows), its date and mode the .gz's own.
static int gz_member(const char *path, struct utar_entry *e, char **name, char *err, int errcap) {
    struct stat st;
    unsigned char magic[2], isz[4];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return failf(err, errcap, -ENOENT, "cannot open %s", path);
    int ok = fstat(fd, &st) == 0 && st.st_size >= 18 &&
             ub_read_at(fd, 0, magic, 2) == 0 && magic[0] == 0x1F && magic[1] == 0x8B &&
             ub_read_at(fd, (unsigned long)st.st_size - 4, isz, 4) == 0;
    close(fd);
    if (!ok) return failf(err, errcap, -EINVAL, "%s is not a gzip file", path);
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    size_t l = strlen(b);
    if (!(*name = strndup(b, l > 3 ? l - 3 : l))) return failf(err, errcap, -ENOMEM, "out of memory");
    *e = (struct utar_entry){ .name = *name, .size = ub_le32(isz), .mtime = st.st_mtime,
                              .mode = st.st_mode & 0777, .type = '0', .link = "", .uname = "", .gname = "" };
    return 0;
}

static struct parser *parser_new(void *ctx, char *err, int errcap) {
    struct parser *p = calloc(1, sizeof *p);
    if (!p) { failf(err, errcap, -ENOMEM, "out of memory"); return 0; }
    p->ctx = ctx;
    p->err = err;
    p->errcap = errcap;
    return p;
}

// The listing callback's "non-zero stops" as the parser's -1; a listing
// never wants a member's data.
struct lister { utar_entry_fn fn; void *ctx; };
static int list_entry(void *ctx, const struct utar_entry *e) {
    struct lister *l = ctx;
    return l->fn(l->ctx, e) ? -1 : 0;
}

int utar_list(const char *path, const struct utar_opts *o, utar_entry_fn fn, void *ctx, char *err, int errcap) {
    if (err && errcap > 0) err[0] = 0;
    if (!o && utar_kind_of(path) == UTAR_GZ) {
        struct utar_entry e;
        char *name = 0;
        int rc = gz_member(path, &e, &name, err, errcap);
        if (!rc) fn(ctx, &e);
        free(name);
        return rc;
    }
    struct lister l = { fn, ctx };
    struct parser *p = parser_new(&l, err, errcap);
    if (!p) return -ENOMEM;
    p->on_entry = list_entry;
    int rc = walk(path, o, p);
    parser_free(p);
    return rc;
}

// --- extracting -------------------------------------------------------

struct many {
    utar_route route;
    void *ctx;
    const char *want;           // utar_extract(): this member alone, `out` given
    utar_progress progress;
    void *pctx;
    const struct utar_opts *o;
    char *out;                  // the member being written: heap
    struct upartfile f;
    unsigned long long got, size, done_all;
    int done;                   // `want` is written
    char *err;
    int errcap, rc;
};

// `m->out` and the member's size are set. The set-ID bits are not taken
// from an archive.
static int open_out(struct many *m, const struct utar_entry *e) {
    m->got = 0;
    // Whoever is not a command may have a reader waiting for the name.
    if (upartfile_open(&m->f, m->out, e->mode, e->mtime, !(m->o && m->o->no_sync)) == 0) return 0;
    return m->rc = failf(m->err, m->errcap, errno == ENOMEM ? -ENOMEM : -EACCES, "cannot write %s", m->out);
}

static int m_data(void *ctx, const unsigned char *d, unsigned long n) {
    struct many *m = ctx;
    int to = m->o && m->o->to_fd ? m->o->out_fd : m->f.fd;
    unsigned long put = 0;
    while (put < n) {
        long w = write(to, d + put, n - put);
        if (w <= 0) {
            m->rc = failf(m->err, m->errcap, -EIO, "writing %s failed", m->out);
            return 1;
        }
        put += (unsigned long)w;
    }
    m->got += n;
    m->done_all += n;
    if (n && m->progress && m->progress(m->pctx, (unsigned long)(m->want ? m->got : m->done_all),
                                        (unsigned long)(m->want ? m->size : 0))) {
        m->rc = failf(m->err, m->errcap, -EINTR, "stopped");
        return 1;
    }
    return 0;
}

static int m_end(void *ctx) {
    struct many *m = ctx;
    if (m->o && m->o->to_fd) return 0;
    if (m->got != m->size) {
        upartfile_drop(&m->f);
        m->rc = failf(m->err, m->errcap, -EINVAL, "%s came out at %llu bytes of %llu", m->out, m->got, m->size);
        return 1;
    }
    if (upartfile_done(&m->f, !(m->o && m->o->no_sync)) != 0) {
        m->rc = failf(m->err, m->errcap, -EIO, "writing %s failed", m->out);
        return 1;
    }
    m->done = 1;
    return m->want != 0;                        // the one asked for: stop here
}

static int m_entry(void *ctx, const struct utar_entry *e) {
    struct many *m = ctx;
    if (m->want) {
        if (e->is_dir || strcmp(e->name, m->want)) return 0;
    } else {
        free(m->out);
        if (!(m->out = m->route(m->ctx, e)) || e->is_dir) return 0;
    }
    m->size = e->size;
    if (m->o && m->o->to_fd) return 1;
    return open_out(m, e) ? -1 : 1;
}

static int gz_file_out(void *ctx, const uint8_t *data, size_t n) {
    return m_data(ctx, data, (unsigned long)n);
}

// A lone .gz into m->out.
static int extract_gz(const char *path, const struct utar_entry *e, struct many *m) {
    unsigned long n = 0;
    unsigned char *buf = malloc(CHUNK);
    int fd = open(path, O_RDONLY);
    int rc = !buf ? failf(m->err, m->errcap, -ENOMEM, "out of memory")
           : fd < 0 ? failf(m->err, m->errcap, -ENOENT, "cannot open %s", path)
           : slurp(fd, path, &buf, &n, CHUNK, m->err, m->errcap);
    if (fd >= 0) close(fd);
    if (!rc) rc = open_out(m, e);
    if (!rc) {
        struct uinflate_scratch *sc = malloc(sizeof *sc);
        size_t outlen = 0;
        m->size = e->size;
        int r = sc ? uinflate(buf, n, UINFLATE_GZIP, sc, gz_file_out, m, &outlen) : -ENOMEM;
        free(sc);
        if (r == -ENOMEM) rc = failf(m->err, m->errcap, r, "out of memory");
        else if (r < 0) rc = m->rc ? m->rc : failf(m->err, m->errcap, -EINVAL, "%s: %s", path, uinflate_error());
        m->size = m->got;   // ISIZE is mod 2^32; the stream's own end is the truth
        if (!rc) { m_end(m); rc = m->rc; }
    }
    free(buf);
    return rc;
}

static int extract(const char *path, struct many *m) {
    int rc = 0;
    if (!m->o && utar_kind_of(path) == UTAR_GZ) {
        struct utar_entry e;
        char *name = 0;
        rc = gz_member(path, &e, &name, m->err, m->errcap);
        if (!rc && m->route) m->out = m->route(m->ctx, &e);
        if (!rc && m->out && (!m->want || !strcmp(m->want, name))) rc = extract_gz(path, &e, m);
        free(name);
    } else {
        struct parser *p = parser_new(m, m->err, m->errcap);
        if (!p) rc = -ENOMEM;
        else {
            p->on_entry = m_entry;
            p->on_data = m_data;
            p->on_end = m_end;
            rc = walk(path, m->o, p);
            parser_free(p);
        }
    }
    upartfile_drop(&m->f);                      // a walk that ended mid-member
    if (m->rc) rc = m->rc;
    if (!rc && m->want && !m->done) rc = failf(m->err, m->errcap, -ENOENT, "%s is not in %s", m->want, path);
    free(m->out);
    return rc;
}

int utar_extract(const char *path, const char *name, const char *out_path,
                 utar_progress progress, void *ctx, char *err, int errcap) {
    if (err && errcap > 0) err[0] = 0;
    struct many m = { .want = name, .progress = progress, .pctx = ctx, .err = err, .errcap = errcap };
    if (!(m.out = strdup(out_path))) return failf(err, errcap, -ENOMEM, "out of memory");
    return extract(path, &m);
}

int utar_extract_many(const char *path, const struct utar_opts *o, utar_route route, void *ctx,
                      utar_progress progress, void *pctx, char *err, int errcap) {
    if (err && errcap > 0) err[0] = 0;
    struct many m = { .route = route, .ctx = ctx, .progress = progress, .pctx = pctx, .o = o,
                      .err = err, .errcap = errcap };
    return extract(path, &m);
}

// --- writing ----------------------------------------------------------

static const char *label(const struct utar_writer *w) { return w->part ? w->part : "the archive"; }

static int raw_write(int fd, const void *b, unsigned long n) {
    const unsigned char *p = b;
    while (n) {
        long w = write(fd, p, n);
        if (w <= 0) return -1;
        p += w;
        n -= (unsigned long)w;
    }
    return 0;
}

// Sends the buffered tar bytes on: gzipped as one piece, or as they are.
static int emit(struct utar_writer *w, int last) {
    if (!w->gz) {
        int r = w->fill ? raw_write(w->fd, w->buf, w->fill) : 0;
        w->fill = 0;
        return r;
    }
    size_t zl = 0;
    if (udeflate_gz_piece(&w->gzs, w->buf, w->fill, last, w->zbuf, w->zcap, &zl) != 0) return -1;
    w->fill = 0;
    return raw_write(w->fd, w->zbuf, zl);
}

static int put(struct utar_writer *w, const void *d, unsigned long n) {
    const unsigned char *p = d;
    while (n) {
        unsigned long room = w->cap - w->fill, take = n < room ? n : room;
        memcpy(w->buf + w->fill, p, take);
        w->fill += take; p += take; n -= take;
        if (w->fill == w->cap && emit(w, 0)) return -1;
    }
    return 0;
}

static int begin(struct utar_writer *w, int gzip, int level) {
    w->gz = gzip;
    w->gzs.level = level ? (enum udeflate_level)level : UDEFLATE_NORMAL;
    w->cap = gzip ? GZ_PIECE : CHUNK;
    w->buf = malloc(w->cap);
    w->zcap = (unsigned long)udeflate_bound(w->cap) + 64;
    w->zbuf = gzip ? malloc(w->zcap) : 0;
    return w->buf && (!gzip || w->zbuf);
}

// A plain file's mode, not a program's: 0644 of what the umask allows.
static void chmod_plain(int fd) {
    struct stat st;
    if (fstat(fd, &st) == 0) fchmod(fd, st.st_mode & 0644);
}

int utar_create_begin(struct utar_writer *w, const char *out_path, int gzip, int level,
                      char *err, int errcap) {
    memset(w, 0, sizeof *w);
    w->fd = -1;
    if (!(w->out = strdup(out_path)) || !begin(w, gzip, level)) { utar_create_abort(w); return failf(err, errcap, -ENOMEM, "out of memory"); }
    if ((w->fd = upartfile_scratch(out_path, &w->part)) < 0) {
        utar_create_abort(w);
        return failf(err, errcap, -EACCES, "cannot write %s", out_path);
    }
    chmod_plain(w->fd);
    return 0;
}

int utar_create_fd(struct utar_writer *w, int fd, int gzip, int level, char *err, int errcap) {
    memset(w, 0, sizeof *w);
    w->fd = fd;
    if (begin(w, gzip, level)) return 0;
    utar_create_abort(w);
    return failf(err, errcap, -ENOMEM, "out of memory");
}

static void oct(unsigned char *f, int width, unsigned long long v) {
    // width-1 octal digits and a NUL, the form every tar reads; one that
    // does not fit is GNU's base-256, the top bit set.
    if (v >> (3 * (width - 1) < 64 ? 3 * (width - 1) : 63)) {
        for (int i = width - 1; i >= 0; i--) { f[i] = (unsigned char)v; v >>= 8; }
        f[0] |= 0x80;
        return;
    }
    f[width - 1] = 0;
    for (int i = width - 2; i >= 0; i--) { f[i] = (unsigned char)('0' + (v & 7)); v >>= 3; }
}

static int seal(struct utar_writer *w, unsigned char *h) {
    memset(h + 148, ' ', 8);
    unsigned long sum = 0;
    for (int i = 0; i < BLOCK; i++) sum += h[i];
    oct(h + 148, 7, sum);
    h[155] = ' ';
    return put(w, h, BLOCK);
}

static const unsigned char ZEROES[BLOCK * 2];

// The names of `uid` and `gid`, kept from one member to the next.
static void owner_names(struct utar_writer *w, unsigned uid, unsigned gid) {
    if (w->named && w->uid == uid && w->gid == gid) return;
    char *buf = malloc(4096);
    struct passwd pw, *pr = 0;
    struct group gr, *g = 0;
    w->uname[0] = w->gname[0] = 0;
    if (buf && getpwuid_r(uid, &pw, buf, 4096, &pr) == 0 && pr) snprintf(w->uname, sizeof w->uname, "%s", pr->pw_name);
    if (buf && getgrgid_r(gid, &gr, buf, 4096, &g) == 0 && g) snprintf(w->gname, sizeof w->gname, "%s", g->gr_name);
    free(buf);
    w->uid = uid;
    w->gid = gid;
    w->named = 1;
}

// One ustar header. A name ustar cannot hold (100 bytes, or a 155-byte
// prefix and 100 at a '/') goes first as a GNU long-name member. `st`
// NULL: a folder with nothing on the disk to take its mode from.
static int header_out(struct utar_writer *w, const char *name, int type, unsigned long long size,
                      const struct stat *st) {
    unsigned char h[BLOCK];
    size_t len = strlen(name);
    const char *base = name, *prefix = "";
    size_t plen = 0;
    if (len > 100) {
        const char *slash = 0;
        for (const char *s = name; *s; s++)
            if (*s == '/' && (size_t)(s - name) <= 155 && strlen(s + 1) <= 100 && s + 1 != name + len) slash = s;
        if (slash) { prefix = name; plen = (size_t)(slash - name); base = slash + 1; }
        else {
            memset(h, 0, sizeof h);
            memcpy(h, "././@LongLink", 13);
            oct(h + 100, 8, 0644); oct(h + 108, 8, 0); oct(h + 116, 8, 0);
            oct(h + 124, 12, len + 1); oct(h + 136, 12, 0);
            h[156] = 'L';
            memcpy(h + 257, "ustar  ", 8);
            if (seal(w, h) || put(w, name, len + 1) || put(w, ZEROES, pad_of(len + 1))) return -1;
            base = name;   // truncated below; the long name is what readers use
        }
    }
    unsigned uid = st ? st->st_uid : 0, gid = st ? st->st_gid : 0;
    owner_names(w, uid, gid);
    memset(h, 0, sizeof h);
    memcpy(h, base, strlen(base) < 100 ? strlen(base) : 100);
    oct(h + 100, 8, st ? st->st_mode & 07777 : 0755);
    oct(h + 108, 8, uid);
    oct(h + 116, 8, gid);
    oct(h + 124, 12, size);
    oct(h + 136, 12, st && st->st_mtime > 0 ? (unsigned long long)st->st_mtime : 0);
    h[156] = (unsigned char)type;
    memcpy(h + 257, "ustar", 6);
    memcpy(h + 263, "00", 2);
    memcpy(h + 265, w->uname, strlen(w->uname));
    memcpy(h + 297, w->gname, strlen(w->gname));
    if (plen) memcpy(h + 345, prefix, plen);
    return seal(w, h);
}

int utar_add_dir(struct utar_writer *w, const char *name, const char *src_path, char *err, int errcap) {
    struct stat st;
    if (src_path && stat(src_path, &st) != 0) return failf(err, errcap, -ENOENT, "cannot read %s", src_path);
    size_t l = strlen(name);
    char *n;
    if (asprintf(&n, "%s%s", name, l && name[l - 1] == '/' ? "" : "/") < 0)
        return failf(err, errcap, -ENOMEM, "out of memory");
    int bad = header_out(w, n, '5', 0, src_path ? &st : 0);
    free(n);
    return bad ? failf(err, errcap, -EIO, "writing %s failed", label(w)) : 0;
}

int utar_add_file(struct utar_writer *w, const char *name, const char *src_path,
                  utar_progress progress, void *ctx, char *err, int errcap) {
    struct stat st;
    int fd = open(src_path, O_RDONLY);
    if (fd < 0) return failf(err, errcap, errno == ENOENT ? -ENOENT : -EACCES, "cannot open %s", src_path);
    if (fstat(fd, &st) != 0) { close(fd); return failf(err, errcap, -EIO, "cannot read %s", src_path); }
    unsigned long long size = (unsigned long long)st.st_size;
    unsigned char *buf = malloc(CHUNK);
    if (!buf) { close(fd); return failf(err, errcap, -ENOMEM, "out of memory"); }
    if (header_out(w, name, '0', size, &st)) {
        free(buf);
        close(fd);
        return failf(err, errcap, -EIO, "writing %s failed", label(w));
    }
    unsigned long long done = 0;
    int rc = 0;
    while (done < size) {
        long r = read(fd, buf, CHUNK);
        if (r <= 0) break;
        if ((unsigned long long)r > size - done) r = (long)(size - done);
        if (put(w, buf, (unsigned long)r)) { rc = failf(err, errcap, -EIO, "writing %s failed", label(w)); break; }
        done += (unsigned long long)r;
        if (progress && progress(ctx, (unsigned long)done, (unsigned long)size)) {
            rc = failf(err, errcap, -EINTR, "stopped");
            break;
        }
    }
    free(buf);
    close(fd);
    if (!rc && done != size) rc = failf(err, errcap, -EIO, "%s changed while it was read", src_path);
    if (!rc && put(w, ZEROES, pad_of(size))) rc = failf(err, errcap, -EIO, "writing %s failed", label(w));
    return rc;
}

static void release(struct utar_writer *w) {
    free(w->buf); free(w->zbuf);
    free(w->part); free(w->out);
    w->buf = w->zbuf = 0;
    w->part = w->out = 0;
}

int utar_create_end(struct utar_writer *w, char *err, int errcap) {
    int bad = put(w, ZEROES, sizeof ZEROES) || emit(w, 1), rc = 0;
    if (w->part) {
        bad |= fsync(w->fd) != 0;
        close(w->fd);
    }
    w->fd = -1;
    if (bad) {
        if (w->part) unlink(w->part);
        rc = failf(err, errcap, -EIO, "finishing %s failed", label(w));
    } else if (w->part && rename(w->part, w->out) != 0) {
        unlink(w->part);
        rc = failf(err, errcap, -EIO, "cannot rename %s into place", w->part);
    }
    release(w);
    return rc;
}

void utar_create_abort(struct utar_writer *w) {
    if (w->part && w->fd >= 0) { close(w->fd); unlink(w->part); }
    w->fd = -1;
    release(w);
}
