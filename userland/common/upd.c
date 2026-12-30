// See upd.h, and docs/design/update-design.md for the why.
#include <stdarg.h>
#include <stdio.h>
#include "base/ugrow.h"
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>

#include "rt/sys.h"
#include "base/usetting.h"
#include "update_abi.h"
#include "query_abi.h"   // QUERY_VERSION, for upd_machine_build()
#include "uhash.h"
#include "uhttp.h"
#include "common/upd.h"
#include "base/ucomponent.h"
#include "base/ubootcfg.h"
#include "base/ubootrefresh.h"
#include "base/human.h"
#include "version.h"     // SAUNAOS_VERSION, generated -- tools/build/gen_version.sh
#include "base/ubuild.h"  // ubuild_id: the stamps as arrays
#include "kappend.h"

#define MANIFEST_MAX (1024u * 1024u)
#define KERNEL_PATH  "/boot/kernel.bin"
#define KERNEL_OLD   "/boot/kernel.old"
#define GRUB_CFG     "/boot/grub/grub.cfg"
#define DEFAULT_SERVER "http://10.0.2.2:8080"

static int g_log_fd = -1;

// The run's log, UPD_LOG_PATH: opened afresh by each run, and closed by
// every way out of one -- a long-running app (Software)
// would otherwise hold it between runs.
static int mkdir_parents(const char *path);
static void log_open(void) {
    mkdir_parents(UPD_LOG_PATH);
    if (g_log_fd >= 0) close(g_log_fd);
    g_log_fd = open(UPD_LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC);
}

static void log_close(void) {
    if (g_log_fd >= 0) close(g_log_fd);
    g_log_fd = -1;
}

static void say_at(const struct upd_hooks *h, int level, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
static void say_at(const struct upd_hooks *h, int level, const char *fmt, ...) {
    char line[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (level <= UPD_LOG_FILE && g_log_fd >= 0) {
        char stamp[16] = "";
        time_t now = time(0);
        struct tm tm;
        if (localtime_r(&now, &tm)) strftime(stamp, sizeof stamp, "%H:%M:%S ", &tm);
        write(g_log_fd, stamp, strlen(stamp));
        write(g_log_fd, line, strlen(line));
        write(g_log_fd, "\n", 1);
    }
    if (h && h->log_at) h->log_at(h->ctx, level, line);
    else if (h && h->log && level <= UPD_LOG_FILE) h->log(h->ctx, line);
}
#define say(h, ...)     say_at(h, UPD_LOG_STEP, __VA_ARGS__)
#define problem(h, ...) say_at(h, UPD_LOG_PROBLEM, __VA_ARGS__)
#define per_file(h, ...) say_at(h, UPD_LOG_FILE, __VA_ARGS__)
#define debug(h, ...)   say_at(h, UPD_LOG_DEBUG, __VA_ARGS__)

static void progress(const struct upd_hooks *h, const struct upd_plan *p, int idx) {
    if (h && h->progress) h->progress(h->ctx, p, idx);
}

static int cancelled(const struct upd_hooks *h) {
    return h && h->cancelled && h->cancelled(h->ctx);
}

static void set_error(struct upd_plan *p, const struct upd_hooks *h, const char *msg) {
    snprintf(p->error, sizeof p->error, "%s", msg);
    problem(h, "error: %s", msg);
}

// ---- small file helpers ---------------------------------------------------

static int exists(const char *path, uint64_t *size) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (size) *size = (uint64_t)st.st_size;
    return S_ISDIR(st.st_mode) ? 2 : 1;
}

// crc32 of a whole file, streamed: a library is megabytes and the heap
// need not hold it. 0 on success.
static int file_crc(const char *path, uint32_t *out) {
    const struct uhash_alg *alg = uhash_find("crc32");
    int fd = open(path, O_RDONLY);
    if (!alg || fd < 0) { if (fd >= 0) close(fd); return -1; }
    static unsigned char buf[32768];
    union uhash_ctx c;
    alg->init(&c);
    long n;
    while ((n = read(fd, buf, sizeof buf)) > 0) alg->update(&c, buf, (size_t)n);
    close(fd);
    if (n < 0) return -1;
    unsigned char d[UHASH_DIGEST_MAX];
    alg->final(&c, d);
    *out = ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 8) | d[3];
    return 0;
}

static int mkdir_parents(const char *path) {
    char dir[UPD_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", path);
    for (char *s = dir + 1; *s; s++) {
        if (*s != '/') continue;
        *s = '\0';
        if (!exists(dir, 0) && mkdir(dir, 0755) != 0) return -1;
        *s = '/';
    }
    return 0;
}

static void staged_name(const struct upd_file *f, char *out, size_t cap) {
    if (f->flags & (UPD_F_KERNEL | UPD_F_KERNEL_GZ)) snprintf(out, cap, "%s", UPD_KERNEL_STAGED);
    else snprintf(out, cap, "%s%s", f->path, UPDATE_STAGED_SUFFIX);
}

// ---- /boot ----------------------------------------------------------------
//
// /boot is FAT32 and mounted read-only by policy (mount_boot_auto()).
// There is no remount: umount and mount again, as `remote.py flash` does.

static int boot_mount(int writable) {
    struct query_fsinfo fs;
    for (int i = 0; ; i++) {
        if (sys_query_record(QUERY_FSINFO, i, &fs, sizeof fs) <= 0) return -1;
        if (!(fs.flags & QUERY_FS_MOUNTED) || strcmp(fs.point, "/boot") != 0) continue;
        int ro = (fs.flags & QUERY_FS_RDONLY) != 0;
        if (ro == !writable) return 0;
        struct mount_request req;
        memset(&req, 0, sizeof req);
        snprintf(req.source, sizeof req.source, "%s", fs.device);
        req.point = "/boot";
        if (!writable) req.flags = SYS_MNT_RDONLY;
        if (sys_umount("/boot") < 0) return -1;
        if (sys_mount(&req) == 0) return 0;
        req.flags = SYS_MNT_RDONLY;   // put it back as it was, at least
        sys_mount(&req);
        return -1;
    }
}

// Which kernel image this machine's GRUB can load, from the record of
// what its core carries (base/ubootrefresh.h); no record means the ELF,
// which every GRUB reads (remote.py flash makes the same call).
static unsigned kernel_variant(void) {
    char *rec = ubootrefresh_record();
    unsigned v = ubootrefresh_has(rec, "gzio") ? UPD_F_KERNEL_GZ : UPD_F_KERNEL;
    free(rec);
    return v;
}

// ---- the manifest ---------------------------------------------------------

struct growbuf { char *p; size_t len, cap; };

static int grow_sink(void *ctx, const void *data, size_t len) {
    struct growbuf *b = ctx;
    if (b->len + len + 1 > MANIFEST_MAX) return -1;
    if (b->len + len + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 65536;
        while (cap < b->len + len + 1) cap *= 2;
        char *np = realloc(b->p, cap);
        if (!np) return -1;
        b->p = np;
        b->cap = cap;
    }
    memcpy(b->p + b->len, data, len);
    b->len += len;
    b->p[b->len] = '\0';
    return 0;
}

// A server that stops answering fails the run rather than holding it --
// and Software's Updates page, whose window cannot close while a job runs.
#define UPD_READ_TIMEOUT_MS 30000u

static void url_for(const struct upd_plan *p, const char *rest, char *out, size_t cap) {
    snprintf(out, cap, "%s%s", p->base, rest);
}

// %XX -> the byte, in place. 0, or -1 for a malformed escape (refused
// rather than passed through: it would name a different file).
static int unquote(char *s) {
    char *w = s;
    for (const char *r = s; *r; r++) {
        if (*r != '%') { *w++ = *r; continue; }
        int v = 0;
        for (int k = 1; k <= 2; k++) {
            char c = r[k];
            int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                  : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
            if (d < 0) return -1;
            v = v * 16 + d;
        }
        if (!v) return -1;
        *w++ = (char)v;
        r += 2;
    }
    *w = '\0';
    return 0;
}

// A PATH IS ONE NAME, written plainly: no control byte (an encoded newline
// became a second line of the pending list -- a `-` there deletes any file
// at boot), no empty or `.` component, no trailing slash. The server is
// unauthenticated; this bounds what it can name, not what it can send.
static int path_is_plain(const char *path) {
    for (const unsigned char *c = (const unsigned char *)path; *c; c++)
        if (*c < 0x20 || *c == 0x7f) return 0;
    size_t n = strlen(path);
    if (n < 2 || path[n - 1] == '/') return 0;
    if (strstr(path, "//") || strstr(path, "/./")) return 0;
    if (n >= 2 && !strcmp(path + n - 2, "/.")) return 0;
    return 1;
}

// A manifest's quoted path, unquoted in place. 0, or -1 for one refused.
static int take_path(char *path) {
    if (path[0] != '/' || unquote(path) != 0) return -1;
    size_t n = strlen(path);
    if (strstr(path, "/../") || (n >= 3 && !strcmp(path + n - 3, "/..")))
        return -1;   // a path that climbs out is refused, not normalised
    return path_is_plain(path) ? 0 : -1;
}

// `<crc> <size> <path> [opts]`, opts a comma list of new-only, kernel,
// kernel-gz and src=<server path>. <path> is URL-quoted -- some names
// have spaces -- and stays quoted as the request path. A line this
// parser does not understand is SKIPPED and counted, never guessed at.
static int parse_line(char *line, struct upd_file *f) {
    memset(f, 0, sizeof *f);
    char *save = 0;
    char *crc = strtok_r(line, " \t", &save);
    char *size = strtok_r(0, " \t", &save);
    char *path = strtok_r(0, " \t", &save);
    char *opts = strtok_r(0, " \t", &save);
    if (!crc || !size || !path || path[0] != '/') return -1;
    char *end;
    unsigned long c = strtoul(crc, &end, 10);
    if (*end) return -1;
    unsigned long long n = strtoull(size, &end, 10);
    if (*end) return -1;
    if (strlen(path) + sizeof UPDATE_STAGED_SUFFIX > sizeof f->path) return -1;
    f->crc = (uint32_t)c;
    f->size = n;
    snprintf(f->src, sizeof f->src, "%s", path);
    if (take_path(path) != 0) return -1;
    snprintf(f->path, sizeof f->path, "%s", path);
    if (opts) {
        char *s2 = 0;
        for (char *o = strtok_r(opts, ",", &s2); o; o = strtok_r(0, ",", &s2)) {
            if (!strcmp(o, "new-only")) f->flags |= UPD_F_NEW_ONLY;
            else if (!strcmp(o, "if-missing")) f->flags |= UPD_F_IF_MISSING;
            else if (!strcmp(o, "kernel")) f->flags |= UPD_F_KERNEL;
            else if (!strcmp(o, "kernel-gz")) f->flags |= UPD_F_KERNEL_GZ;
            else if (!strncmp(o, "component=", 10) && strlen(o + 10) < sizeof f->component)
                snprintf(f->component, sizeof f->component, "%s", o + 10);
            else if (!strncmp(o, "src=", 4) && o[4] == '/') snprintf(f->src, sizeof f->src, "%s", o + 4);
        }
    }
    // THE KERNEL GOES WHERE GRUB READS IT, whatever path the manifest names.
    if (f->flags & (UPD_F_KERNEL | UPD_F_KERNEL_GZ))
        snprintf(f->path, sizeof f->path, "%s", KERNEL_PATH);
    // /boot TAKES THE KERNEL ONLY. It is read-only at the boot that applies
    // a staged set, so anything else staged there could never land.
    else if (!strncmp(f->path, "/boot/", 6) || !strcmp(f->path, "/boot")) return -1;
    return 0;
}

static int parse_manifest(struct upd_plan *p, char *text, const struct upd_hooks *h) {
    int lines = 0;
    for (char *c = text; *c; c++) if (*c == '\n') lines++;
    p->files = calloc((size_t)lines + 1, sizeof *p->files);
    if (!p->files) return -1;
    int bad = 0;
    char *save = 0;
    for (char *l = strtok_r(text, "\n", &save); l; l = strtok_r(0, "\n", &save)) {
        size_t len = strlen(l);
        if (len && l[len - 1] == '\r') l[len - 1] = '\0';
        if (l[0] == '#') {
            if (!strncmp(l, "# version ", 10)) snprintf(p->version, sizeof p->version, "%s", l + 10);
            else if (!strncmp(l, "# built ", 8)) snprintf(p->built, sizeof p->built, "%s", l + 8);
            else if (!strncmp(l, "# commit ", 9)) snprintf(p->commit, sizeof p->commit, "%s", l + 9);
            continue;
        }
        if (!l[0]) continue;
        if (parse_line(l, &p->files[p->count]) == 0) p->count++;
        else bad++;
    }
    if (bad) say(h, "manifest: ignored %d line%s this client does not understand", bad,
                 bad == 1 ? "" : "s");
    return p->count ? 0 : -1;
}

// ---- the record of what was applied ----------------------------------------

static char *read_whole(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return 0;
    struct growbuf b = { 0 };
    static char chunk[4096];   // static: the ring-3 frame budget is 2 KiB
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, fp)) > 0) {
        if (grow_sink(&b, chunk, n) != 0) { free(b.p); fclose(fp); return 0; }
    }
    fclose(fp);
    return b.p;
}

// ---- the stat cache --------------------------------------------------------
//
// GIT'S INDEX FOR THE CHECK: each file's crc as last read, with the size,
// mtime and inode it had then. A file whose stat still matches is not read
// again -- rsync's quick check -- so a check reads only what changed. It
// misses a file rewritten in place to the same size with its mtime set
// back; `update --verify` (UPD_CHECK_VERIFY) reads everything regardless.
//
// **THE RACY ENTRY**: a file written in the same clock tick as the cache
// can change again without its mtime moving, so an entry whose mtime is
// within a second of the cache file's own is never trusted -- git's
// racy-git rule, judged by the filesystem's clock on both sides.
struct sc_ent {
    char *path;
    uint64_t size, ino;
    int64_t mtime_ns;
    uint32_t crc;
};
struct statcache {
    struct sc_ent *e;
    int n, cap;
    int64_t written_ns;   // the cache file's own mtime
};

static int64_t stat_mtime_ns(const struct stat *st) {
    return (int64_t)st->st_mtim.tv_sec * 1000000000LL + st->st_mtim.tv_nsec;
}

static int sc_cmp(const void *a, const void *b) {
    return strcmp(((const struct sc_ent *)a)->path, ((const struct sc_ent *)b)->path);
}

static void sc_free(struct statcache *c) {
    for (int i = 0; i < c->n; i++) free(c->e[i].path);
    free(c->e);
    memset(c, 0, sizeof *c);
}

static int sc_add(struct statcache *c, const char *path, const struct stat *st, uint32_t crc) {
    char *dup = strdup(path);
    if (!dup || !UGROW(c->e, c->cap, c->n + 1)) { free(dup); return -1; }
    c->e[c->n++] = (struct sc_ent){ dup, (uint64_t)st->st_size, (uint64_t)st->st_ino,
                                    stat_mtime_ns(st), crc };
    return 0;
}

// Lines: crc size mtime-ns inode path. A line that does not parse is
// dropped, and its file is read.
static void sc_load(struct statcache *c) {
    memset(c, 0, sizeof *c);
    struct stat cst;
    if (stat(UPD_STATCACHE_PATH, &cst) != 0) return;
    char *txt = read_whole(UPD_STATCACHE_PATH);
    if (!txt) return;
    c->written_ns = stat_mtime_ns(&cst);
    char *save = 0;
    for (char *l = strtok_r(txt, "\n", &save); l; l = strtok_r(0, "\n", &save)) {
        unsigned crc;
        unsigned long long size, ino;
        long long mt;
        int off = 0;
        if (l[0] == '#' || sscanf(l, "%x %llu %lld %llu %n", &crc, &size, &mt, &ino, &off) != 4
            || l[off] != '/')
            continue;
        struct stat st = { 0 };
        st.st_size = (off_t)size;
        st.st_ino = (ino_t)ino;
        st.st_mtim.tv_sec = (time_t)(mt / 1000000000LL);
        st.st_mtim.tv_nsec = (long)(mt % 1000000000LL);
        if (sc_add(c, l + off, &st, crc) != 0) break;
    }
    free(txt);
    qsort(c->e, (size_t)c->n, sizeof *c->e, sc_cmp);
}

// `path`'s crc: the cache's when `st` still matches an entry that is not
// racy (and `verify` is off), else read. Either way it goes into `now`,
// the cache this check writes. 0, or -1 when the file cannot be read.
static int sc_crc(const struct statcache *was, struct statcache *now, const char *path,
                  const struct stat *st, int verify, uint32_t *crc, struct upd_plan *p) {
    struct sc_ent key = { .path = (char *)path };
    const struct sc_ent *e = verify || !was->n ? 0
        : bsearch(&key, was->e, (size_t)was->n, sizeof *was->e, sc_cmp);
    if (e && e->size == (uint64_t)st->st_size && e->ino == (uint64_t)st->st_ino
        && e->mtime_ns == stat_mtime_ns(st) && e->mtime_ns + 1000000000LL <= was->written_ns) {
        *crc = e->crc;
    } else {
        if (file_crc(path, crc) != 0) return -1;
        p->read_files++;
    }
    sc_add(now, path, st, *crc);   // out of memory: the next check reads it again
    return 0;
}

// Written beside and renamed over, so a check cut short leaves the old one
// whole. Not being able to write it costs the next check its speed only.
static void sc_write(struct statcache *c, const struct upd_hooks *h) {
    qsort(c->e, (size_t)c->n, sizeof *c->e, sc_cmp);
    const char *tmp = UPD_STATCACHE_PATH ".tmp";
    FILE *fp = fopen(tmp, "w");
    int ok = fp && fprintf(fp, "# crc size mtime-ns inode path -- update's stat cache\n") > 0;
    for (int i = 0; ok && i < c->n; i++)
        ok = fprintf(fp, "%08x %llu %lld %llu %s\n", (unsigned)c->e[i].crc,
                     (unsigned long long)c->e[i].size, (long long)c->e[i].mtime_ns,
                     (unsigned long long)c->e[i].ino, c->e[i].path) > 0;
    if (fp && fclose(fp) != 0) ok = 0;
    if (!ok || rename(tmp, UPD_STATCACHE_PATH) != 0) {   // POSIX: replaces, atomically on TFS3
        debug(h, "could not write %s -- the next check reads every file", UPD_STATCACHE_PATH);
        unlink(tmp);
    }
}

static int listed(const struct upd_plan *p, int n, const char *path) {
    for (int i = 0; i < n; i++) if (!strcmp(p->files[i].path, path)) return 1;
    return 0;
}

// The crc and size the record says `path` was shipped with. 1 if listed.
static int recorded(const char *rec, const char *path, uint32_t *crc, uint64_t *size) {
    for (const char *l = rec; l && *l; ) {
        const char *nl = strchr(l, '\n');
        size_t len = nl ? (size_t)(nl - l) : strlen(l);
        char line[UPD_PATH_MAX * 2 + 64];
        struct upd_file f;
        if (len < sizeof line && l[0] != '#') {
            memcpy(line, l, len);
            line[len] = '\0';
            if (parse_line(line, &f) == 0 && !strcmp(f.path, path)) {
                *crc = f.crc;
                *size = f.size;
                return 1;
            }
        }
        l = nl ? nl + 1 : 0;
    }
    return 0;
}

// DPKG'S CONFFILE RULE, for a new-only file the machine already has: the
// same as shipped is SAME; still what the LAST update shipped (unedited)
// is replaced; anything else -- edited here, or no record to tell -- is
// kept, and the shipped version is fetched to UPD_NEW_DIR instead.
static int conffile_change(struct upd_plan *p, struct upd_file *f, uint64_t size,
                           const char *rec, const struct upd_hooks *h) {
    uint32_t crc, was_crc;
    uint64_t was_size;
    if (file_crc(f->path, &crc) != 0) return UPD_SAME;   // unreadable: leave it be
    if (size == f->size && crc == f->crc) return UPD_SAME;
    if (rec && recorded(rec, f->path, &was_crc, &was_size) && size == was_size && crc == was_crc)
        return UPD_CHANGED;
    char alt[UPD_PATH_MAX];
    if ((size_t)snprintf(alt, sizeof alt, "%s%s", UPD_NEW_DIR, f->path) + sizeof UPDATE_STAGED_SUFFIX
        > sizeof alt) {
        say(h, "%s: changed on this machine -- kept", f->path);
        return UPD_SAME;
    }
    p->conf_kept++;
    say(h, "%s: changed on this machine -- kept; the shipped version is %s", f->path, alt);
    snprintf(f->path, sizeof f->path, "%s", alt);
    uint64_t asz = 0;
    int e = exists(alt, &asz);
    if (!e) return UPD_NEW;
    if (e == 1 && asz == f->size && file_crc(alt, &crc) == 0 && crc == f->crc) return UPD_SAME;
    return e == 2 ? UPD_IGNORED : UPD_CHANGED;
}

// ...and for one it LACKS: absent but listed by the last applied
// manifest means it was installed and then removed here -- a `service
// disable` is a delete -- so it stays removed, dpkg's rule for a deleted
// conffile. With no record to tell by, it is new and installed.
static int conffile_removed(struct upd_plan *p, const struct upd_file *f, const char *rec,
                            const struct upd_hooks *h) {
    uint32_t crc;
    uint64_t size;
    if (!rec || !recorded(rec, f->path, &crc, &size)) return 0;
    p->conf_removed++;
    say(h, "%s: removed on this machine -- not reinstalled", f->path);
    return 1;
}

// Below, with the rest of the optional components.
static void comp_tag(struct upd_file *f);
static int comp_removed_id(const char *id);

// What the last applied manifest listed and this one does not, appended
// as UPD_REMOVE rows. Only the managed trees: a new-only file (/etc,
// /home) is the machine's own once installed, and the kernel has its
// own two-name dance. NO RECORD, NO REMOVALS -- the first update after
// this existed only writes one.
static void find_stale(struct upd_plan *p, const struct upd_hooks *h) {
    char *old = read_whole(UPD_INSTALLED_PATH);
    if (!old) { say(h, "no record of an earlier update, so nothing is removed this time"); return; }
    int lines = 0;
    for (char *c = old; *c; c++) if (*c == '\n') lines++;
    struct upd_file *grown = realloc(p->files, ((size_t)p->count + (size_t)lines + 1) * sizeof *grown);
    if (!grown) { free(old); return; }
    p->files = grown;
    int n = p->count;
    char *save = 0;
    for (char *l = strtok_r(old, "\n", &save); l; l = strtok_r(0, "\n", &save)) {
        if (l[0] == '#' || !l[0]) continue;
        struct upd_file f;
        if (parse_line(l, &f) != 0) continue;
        if (f.flags & (UPD_F_KERNEL | UPD_F_KERNEL_GZ | UPD_F_NEW_ONLY | UPD_F_IF_MISSING)) continue;
        if (listed(p, n, f.path)) continue;
        comp_tag(&f);
        if (comp_removed_id(f.component)) continue;   // removed here on purpose
        uint64_t size = 0;
        if (exists(f.path, &size) != 1) continue;          // gone already, or a directory
        uint32_t crc;
        if (size != f.size || file_crc(f.path, &crc) != 0 || crc != f.crc) {
            say(h, "%s: no longer shipped, but changed on this machine -- kept", f.path);
            p->kept_edited++;
            continue;
        }
        f.change = UPD_REMOVE;
        p->files[p->count++] = f;
        p->removals++;
    }
    free(old);
    if (p->removals)
        say(h, "%d stale file%s to remove", p->removals, p->removals == 1 ? "" : "s");
}

// The manifest, after a `# from <address>` line: the channel this build
// came from, which an add goes back to (upd_machine_source()).
static void write_record(struct upd_plan *p, const struct upd_hooks *h) {
    if (!p->manifest) return;
    mkdir_parents(UPD_INSTALLED_PATH);
    int fd = open(UPD_INSTALLED_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    char from[UPD_URL_MAX + 16];
    int fl = snprintf(from, sizeof from, "# from %s\n", p->base);
    size_t len = strlen(p->manifest);
    if (fd < 0 || write(fd, from, (size_t)fl) != fl || write(fd, p->manifest, len) != (long)len)
        problem(h, "could not record the manifest in %s -- the next update removes nothing",
            UPD_INSTALLED_PATH);
    if (fd >= 0) close(fd);
}

// ---- release notes ----------------------------------------------------------

// This machine's build: the record's `# commit` and `# built`, else the
// commit this program was compiled from -- a machine whose record
// predates the line, or that has none.
static void own_build(char *commit, size_t ccap, char *built, size_t bcap) {
    commit[0] = built[0] = '\0';
    FILE *fp = fopen(UPD_INSTALLED_PATH, "r");
    if (fp) {
        char line[128];
        for (int i = 0; i < 8 && fgets(line, sizeof line, fp); i++) {
            line[strcspn(line, "\r\n")] = '\0';
            if (!strncmp(line, "# commit ", 9)) snprintf(commit, ccap, "%s", line + 9);
            else if (!strncmp(line, "# built ", 8)) snprintf(built, bcap, "%s", line + 8);
        }
        fclose(fp);
    }
    if (!commit[0]) {
        snprintf(commit, ccap, "%s", ubuild_id);
        built[0] = '\0';   // the record's date would describe some other build
    }
}

void upd_machine_commit(char *out, size_t cap) {
    char built[48];
    own_build(out, cap, built, sizeof built);
}

int upd_machine_source(char *out, size_t cap) {
    out[0] = '\0';
    FILE *fp = fopen(UPD_INSTALLED_PATH, "r");
    if (!fp) return 0;
    char line[UPD_URL_MAX + 16];
    for (int i = 0; i < 8 && fgets(line, sizeof line, fp); i++) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strncmp(line, "# from ", 7) && !strncmp(line + 7, "http", 4)) {
            snprintf(out, cap, "%s", line + 7);
            break;
        }
    }
    fclose(fp);
    return out[0] != '\0';
}

// Two short ids name one commit when one is a prefix of the other; a
// "-dirty" suffix is ignored, since the notes only know commits.
static int same_commit(const char *a, const char *b) {
    size_t la = strcspn(a, "-"), lb = strcspn(b, "-");
    size_t n = la < lb ? la : lb;
    return n >= 7 && !strncmp(a, b, n);
}

static int is_sha(const char *s) {
    size_t n = 0;
    for (; s[n]; n++)
        if (!((s[n] >= '0' && s[n] <= '9') || (s[n] >= 'a' && s[n] <= 'f'))) return 0;
    return n >= 7;
}

// `<sha> <new|improved|fixed> <text>`, `<sha> internal <Area>: <text>`
// or `<sha> -`, newest first, read until this machine's own build. The
// visible kinds come first; `internal` -- a change to the OS that nobody
// sees -- is grouped by area under ONE fold (<details>, base/umd.h),
// shut until opened; `-` is a commit that is not the OS's at all (docs,
// tools) and is not shown. The server is unauthenticated, so this is
// text to SHOW and nothing more; a line it does not understand is
// skipped and counted. A server with no notes is not an error.
// A note as a row, in the order read; note_order() then groups them.
static void note_add(struct upd_note **v, int *n, int *cap, int kind, const char *area,
                     const char *text) {
    char *t = strdup(text);
    if (!t || !UGROW(*v, *cap, *n + 1)) { free(t); return; }
    struct upd_note *r = &(*v)[(*n)++];
    r->kind = kind;
    snprintf(r->area, sizeof r->area, "%s", area);
    r->text = t;
}

// The rows in the markdown's order: the kinds, then the areas as first met.
static void note_order(struct upd_plan *p, struct upd_note *raw, int n) {
    p->note = malloc(sizeof *p->note * (size_t)(n ? n : 1));
    if (!p->note) {
        for (int i = 0; i < n; i++) free(raw[i].text);
        return;
    }
    int k = 0;
    for (int kind = UPD_NOTE_NEW; kind <= UPD_NOTE_FIXED; kind++)
        for (int i = 0; i < n; i++)
            if (raw[i].kind == kind) p->note[k++] = raw[i];
    for (int i = 0; i < n; i++) {
        if (raw[i].kind != UPD_NOTE_INTERNAL || !raw[i].text) continue;
        for (int j = i; j < n; j++)
            if (raw[j].kind == UPD_NOTE_INTERNAL && raw[j].text && !strcmp(raw[j].area, raw[i].area)) {
                p->note[k++] = raw[j];
                if (j != i) raw[j].text = 0;   // taken
            }
        raw[i].text = 0;
    }
    p->note_count = k;
}

__attribute__((noinline))   // its request is kilobytes, and upd_check() already holds one
static void fetch_notes(struct upd_plan *p, const struct upd_hooks *h) {
    static const char *const KIND[] = { "new", "improved", "fixed" };
    static const char *const HEAD[] = { "New", "Improved", "Fixed" };
    char url[UPD_URL_MAX + 32];
    url_for(p, "/notes", url, sizeof url);
    struct growbuf b = { 0 };
    struct uhttp_request req;
    memset(&req, 0, sizeof req);
    req.url = url;
    req.read_timeout_ms = UPD_READ_TIMEOUT_MS;
    req.sink = grow_sink;
    req.sink_ctx = &b;
    int nrc = uhttp_fetch(&req);
    debug(h, "GET %s -> %d%s%s", url, req.status, nrc ? ", " : "", nrc ? req.err : "");
    if (nrc != 0 || req.status != 200 || !b.p) {
        free(b.p);
        say(h, "notes: none on this server");
        return;
    }
    char own[24], built[48];
    own_build(own, sizeof own, built, sizeof built);

    struct growbuf sect[3] = { { 0 } };
    // Under the hood, one list per area, in the order the areas first
    // appear (newest first, like everything here).
    enum { AREAS = 12 };
    char area_name[AREAS][24];
    int area_n[AREAS];
    struct growbuf area[AREAS] = { { 0 } };
    int areas = 0;
    int bad = 0;
    struct upd_note *raw = 0;
    int nraw = 0, rawcap = 0;
    char *save = 0;
    for (char *l = strtok_r(b.p, "\n", &save); l; l = strtok_r(0, "\n", &save)) {
        size_t len = strlen(l);
        if (len && l[len - 1] == '\r') l[--len] = '\0';
        if (!l[0] || l[0] == '#') continue;
        char *sp = strchr(l, ' ');
        if (!sp) { bad++; continue; }
        *sp = '\0';
        char *kind = sp + 1, *text = strchr(kind, ' ');
        if (text) *text++ = '\0';
        if (!is_sha(l)) { bad++; continue; }
        if (same_commit(l, own)) { p->notes_since = 1; break; }
        if (!strcmp(kind, "-") && !text) { p->notes_quiet++; continue; }
        if (!strcmp(kind, "internal")) {
            char *colon = text ? strstr(text, ": ") : 0;
            if (!colon || colon == text || colon - text >= 24) { bad++; continue; }
            *colon = '\0';
            const char *what = colon + 2;
            int a = 0;
            while (a < areas && strcmp(area_name[a], text)) a++;
            if (a == areas) {
                if (areas == AREAS) a = AREAS - 1;     // the rest share the last
                else { snprintf(area_name[a], sizeof area_name[a], "%s", text); area_n[a] = 0; areas++; }
            }
            if (grow_sink(&area[a], "- ", 2) || grow_sink(&area[a], what, strlen(what)) ||
                grow_sink(&area[a], "\n", 1))
                break;
            area_n[a]++;
            p->notes_hood++;
            note_add(&raw, &nraw, &rawcap, UPD_NOTE_INTERNAL, area_name[a], what);
            continue;
        }
        int k = 0;
        while (k < 3 && strcmp(kind, KIND[k])) k++;
        if (k == 3 || !text || !text[0]) { bad++; continue; }
        if (grow_sink(&sect[k], "- ", 2) || grow_sink(&sect[k], text, strlen(text)) ||
            grow_sink(&sect[k], "\n", 1))
            break;
        p->notes_count++;
        note_add(&raw, &nraw, &rawcap, k, "", text);
    }
    free(b.p);
    note_order(p, raw, nraw);
    free(raw);
    if (bad) say(h, "notes: ignored %d line%s this client does not understand", bad,
                 bad == 1 ? "" : "s");

    struct growbuf md = { 0 };
    char line[160];
    if (p->notes_count || p->notes_hood) {
        if (!p->notes_since)
            snprintf(line, sizeof line, "Recent changes. This machine's build is not in the "
                     "server's list, so some may be ones it already has.\n\n");
        else if (built[0])
            snprintf(line, sizeof line, "Since this machine's build of %s:\n\n", built);
        else
            snprintf(line, sizeof line, "Since this machine's build:\n\n");
        grow_sink(&md, line, strlen(line));
    }
    for (int k = 0; k < 3; k++) {
        if (!sect[k].p) continue;
        snprintf(line, sizeof line, "### %s\n\n", HEAD[k]);
        grow_sink(&md, line, strlen(line));
        grow_sink(&md, sect[k].p, sect[k].len);
        grow_sink(&md, "\n", 1);
        free(sect[k].p);
    }
    if (p->notes_hood) {
        // ONE FOLDED ROW, its summary the count and each area's share.
        struct k_text t;
        k_text_init(&t, line, sizeof line);
        k_append(&t, "<details>\n<summary>Under the hood -- %d change%s you won't see:", p->notes_hood,
                 p->notes_hood == 1 ? "" : "s");
        for (int a = 0; a < areas && t.len < sizeof line - 40; a++)   // whole ones: a cut count is a wrong one
            k_append(&t, "%s %s %d", a ? "," : "", area_name[a], area_n[a]);
        grow_sink(&md, line, t.len);
        grow_sink(&md, "</summary>\n\n", 12);
        for (int a = 0; a < areas; a++) {
            snprintf(line, sizeof line, "**%s**\n\n", area_name[a]);
            grow_sink(&md, line, strlen(line));
            grow_sink(&md, area[a].p, area[a].len);
            grow_sink(&md, "\n", 1);
            free(area[a].p);
        }
        grow_sink(&md, "</details>\n", 11);
    }
    p->notes = md.p;
    say(h, "notes: %d since %s%s, %d under the hood, %d not the OS's", p->notes_count, own,
        p->notes_since ? "" : " (not in the list)", p->notes_hood, p->notes_quiet);
}

// ---- optional components ----------------------------------------------------
//
// THE MACHINE'S REMOVED COMPONENTS STAY REMOVED (docs/design/software-design.md):
// their lines are neither compared nor fetched, and never stale. The
// server tags each line; a manifest with no tag at all (an older server)
// is tagged here from the machine's own definitions, so it cannot undo
// a removal either.

static struct ucomponent_set g_comp;
// The state file's removed ids, AS WRITTEN -- not only those this
// machine's definitions still name: a removed component whose
// definition went with a build that did not stage it is still removed.
static struct { char (*id)[UCOMPONENT_ID_MAX]; int n, cap; } g_rm;

static void rm_note(const char *id, void *ctx) {
    (void)ctx;
    if (strlen(id) >= UCOMPONENT_ID_MAX || !UGROW(g_rm.id, g_rm.cap, g_rm.n + 1)) return;
    snprintf(g_rm.id[g_rm.n++], UCOMPONENT_ID_MAX, "%s", id);
}

static void comp_load(void) {
    ucomponent_load(&g_comp);
    g_rm.n = 0;
    ucomponent_state_each(rm_note, 0);
}

static int comp_removed_id(const char *id) {
    for (int i = 0; i < g_rm.n && id[0]; i++)
        if (!strcmp(g_rm.id[i], id)) return 1;
    return 0;
}

// The component holding `f`: its tag, or the machine's own reading.
static void comp_tag(struct upd_file *f) {
    if (f->component[0] || (f->flags & (UPD_F_KERNEL | UPD_F_KERNEL_GZ))) return;
    int i = ucomponent_owner(&g_comp, f->path);
    if (i >= 0) snprintf(f->component, sizeof f->component, "%s", g_comp.c[i].id);
}

// A manifest with no tag at all is an older server's: tagged here, from
// the machine's own definitions, line by line.
static void tag_untagged(struct upd_plan *p) {
    for (int i = 0; i < p->count; i++)
        if (p->files[i].component[0]) return;
    for (int i = 0; i < p->count; i++) comp_tag(&p->files[i]);
}

static void apply_components(struct upd_plan *p, const struct upd_hooks *h) {
    comp_load();
    tag_untagged(p);
    for (int i = 0; i < p->count; i++) {
        struct upd_file *f = &p->files[i];
        if (comp_removed_id(f->component)) {
            f->flags |= UPD_F_REMOVED_COMPONENT;
            p->comp_skipped++;
        }
    }
    for (int c = 0; c < g_rm.n; c++) {
        int lines = 0;
        for (int i = 0; i < p->count; i++) lines += !strcmp(p->files[i].component, g_rm.id[c]);
        if (lines)
            say(h, "component %s: removed on this machine -- its %d file%s left out", g_rm.id[c],
                lines, lines == 1 ? "" : "s");
        else
            // KEPT ON THE LIST: a build that did not stage it (NOGPL=1, no
            // compiler) looks exactly like one that dropped it, and the
            // next build may have it again. An unknown id costs one line.
            say(h, "component %s: not in this build -- it stays removed", g_rm.id[c]);
    }
}

// ---- deciding -------------------------------------------------------------

static int lock_take(struct upd_plan *p, const struct upd_hooks *h);   // one run at a time, below
static void lock_drop(void);

static struct ubootcfg g_cfg;   // static: 40 KiB, and the ring-3 frame budget is 2 KiB

// THE UNDO FOR A KERNEL THAT WILL NOT BOOT IS THE PREVIOUS-KERNEL ENTRY,
// so a kernel is refused when GRUB could not offer it: no menu (timeout
// 0, or one this cannot read), or no entry booting kernel.old. NULL, or
// why not. An unset timeout is GRUB waiting for a choice: fine.
static const char *kernel_refusal(void) {
    static char why[160];
    int rc = ubootcfg_load(&g_cfg, GRUB_CFG);
    if (rc < 0) {
        snprintf(why, sizeof why, "%s could not be read%s", GRUB_CFG, rc == -2 ? " (too big)" : "");
        return why;
    }
    if (g_cfg.timeout == 0) return "GRUB on this machine shows no menu (`set timeout=0`), so the "
                                   "previous kernel could not be chosen if a new one failed";
    if (g_cfg.timeout == -2) return "GRUB's timeout is not a plain number, so whether it shows a "
                                    "menu cannot be told";
    if (ubootcfg_previous(&g_cfg) < 0) return "GRUB has no entry for the previous kernel "
                                              "(kernel.old), so it could not be chosen if a new one failed";
    return 0;
}

static void compare_kernel(struct upd_plan *p, const struct upd_hooks *h) {
    unsigned want = kernel_variant();
    uint64_t have_size = 0;
    int have = exists(KERNEL_PATH, &have_size) == 1;
    uint32_t have_crc = 0;
    if (have && file_crc(KERNEL_PATH, &have_crc) != 0) have = 0;
    // EITHER variant matching means this machine runs this build.
    int current = 0;
    for (int i = 0; i < p->count; i++) {
        struct upd_file *f = &p->files[i];
        if ((f->flags & (UPD_F_KERNEL | UPD_F_KERNEL_GZ)) && have &&
            f->crc == have_crc && f->size == have_size) current = 1;
    }
    const char *refuse = current ? 0 : kernel_refusal();
    for (int i = 0; i < p->count; i++) {
        struct upd_file *f = &p->files[i];
        if (!(f->flags & (UPD_F_KERNEL | UPD_F_KERNEL_GZ))) continue;
        if (!(f->flags & want) || !have) { f->change = UPD_IGNORED; continue; }
        if (current) { f->change = UPD_SAME; continue; }
        f->change = UPD_CHANGED;
        if (refuse && !p->kernel_blocked) {
            // And the REST waits too: a userland newer than its kernel is
            // how a flashed laptop once came up with no network (remote.py).
            problem(h, "kernel: cannot update -- %s. Nothing will be installed.", refuse);
            snprintf(p->blocked_why, sizeof p->blocked_why, "%s", refuse);
            p->kernel_blocked = 1;
        }
    }
}

static int check_run(const char *base, struct upd_plan *p, const struct upd_hooks *h, int flags);

// The log stays open for upd_apply() after a check that succeeded.
int upd_check_flags(const char *base, struct upd_plan *p, const struct upd_hooks *h, int flags) {
    if (lock_take(p, h) != 0) return -1;
    int rc = check_run(base, p, h, flags);
    if (rc != 0) log_close();
    lock_drop();
    return rc;
}

int upd_check(const char *base, struct upd_plan *p, const struct upd_hooks *h) {
    return upd_check_flags(base, p, h, 0);
}

// One ordinary file against its manifest line. Its own frame, out of
// check_run()'s: a `struct stat` there took that past ring 3's 2 KiB.
__attribute__((noinline))
static void compare_file(struct upd_plan *p, struct upd_file *f, const char *rec,
                         const struct statcache *was, struct statcache *now,
                         const struct upd_hooks *h) {
    struct stat st;
    int e = stat(f->path, &st) != 0 ? 0 : S_ISDIR(st.st_mode) ? 2 : 1;
    uint64_t size = e ? (uint64_t)st.st_size : 0;
    uint32_t crc;
    if (e == 2) f->change = UPD_IGNORED;           // a directory where a file should be
    else if (!e) f->change = (f->flags & UPD_F_NEW_ONLY) && conffile_removed(p, f, rec, h)
                             ? UPD_SAME : UPD_NEW;
    else if (f->flags & UPD_F_IF_MISSING) f->change = UPD_SAME;   // the machine's own now
    else if (f->flags & UPD_F_NEW_ONLY) f->change = conffile_change(p, f, size, rec, h);
    else if (size != f->size) f->change = UPD_CHANGED;
    else if (sc_crc(was, now, f->path, &st, p->verified, &crc, p) != 0 || crc != f->crc)
        f->change = UPD_CHANGED;
    else f->change = UPD_SAME;
    if (f->change == UPD_CHANGED || f->change == UPD_NEW)
        debug(h, "%s: here %llu bytes, shipped %llu -> %s", f->path, (unsigned long long)size,
              (unsigned long long)f->size, f->change == UPD_NEW ? "new" : "fetch");
}

static int check_run(const char *base, struct upd_plan *p, const struct upd_hooks *h, int flags) {
    memset(p, 0, sizeof *p);
    p->verified = (flags & UPD_CHECK_VERIFY) != 0;
    snprintf(p->base, sizeof p->base, "%s", base);
    size_t bl = strlen(p->base);
    while (bl && p->base[bl - 1] == '/') p->base[--bl] = '\0';

    log_open();

    say(h, "server %s", p->base);
    char url[UPD_URL_MAX + 32];
    url_for(p, "/manifest", url, sizeof url);
    struct growbuf b = { 0 };
    struct uhttp_request req;
    memset(&req, 0, sizeof req);
    req.url = url;
    req.read_timeout_ms = UPD_READ_TIMEOUT_MS;
    req.sink = grow_sink;
    req.sink_ctx = &b;
    int mrc = uhttp_fetch(&req);
    debug(h, "GET %s -> %d%s%s", url, req.status, mrc ? ", " : "", mrc ? req.err : "");
    if (mrc != 0 || req.status != 200 || !b.p) {
        char msg[sizeof req.err + 160];
        if (req.status && req.status != 200) {
            // The body says why (a stale build, no channel named): its
            // first line is worth more than the number.
            char why[96] = "";
            if (b.p) {
                snprintf(why, sizeof why, "%s", b.p);
                why[strcspn(why, "\r\n")] = '\0';
            }
            snprintf(msg, sizeof msg, "the server answered %d for %s%s%s", req.status, url,
                     why[0] ? ": " : "", why);
        }
        else
            snprintf(msg, sizeof msg, "could not fetch %s: %s", url,
                     req.err[0] ? req.err : "no data");
        free(b.p);
        set_error(p, h, msg);
        return -1;
    }
    p->manifest = strdup(b.p);   // parse_manifest() cuts the text up
    int rc = parse_manifest(p, b.p, h);
    free(b.p);
    if (rc != 0) { set_error(p, h, "the manifest lists no files"); return -1; }
    say(h, "manifest: %d files%s%s%s%s", p->count, p->version[0] ? ", version " : "", p->version,
        p->built[0] ? ", built " : "", p->built);
    progress(h, p, -1);
    fetch_notes(p, h);
    apply_components(p, h);

    char mv[48], mb[48];
    upd_machine_build(mv, sizeof mv, mb, sizeof mb);
    p->behind = p->version[0] && upd_build_cmp(p->version, p->built, mv, mb) < 0;
    if (p->behind) say(h, "this build (%s, %s) is OLDER than the one installed (%s%s%s)", p->version,
                       p->built[0] ? p->built : "no date", mv, mb[0] ? ", " : "", mb);

    p->staged_for_boot = exists(UPDATE_PENDING_PATH, 0) == 1;
    p->reboot_required = exists(UPDATE_REBOOT_REQUIRED_PATH, 0) == 1;
    compare_kernel(p, h);
    char *rec = read_whole(UPD_INSTALLED_PATH);
    struct statcache was, now = { 0 };
    sc_load(&was);
    for (int i = 0; i < p->count; i++) {
        if (cancelled(h)) {
            free(rec);
            sc_free(&was);
            sc_free(&now);
            set_error(p, h, "cancelled");
            return -1;
        }
        p->compared = i + 1;
        struct upd_file *f = &p->files[i];
        if (f->flags & (UPD_F_KERNEL | UPD_F_KERNEL_GZ)) {
            // decided above
        } else if (f->flags & UPD_F_REMOVED_COMPONENT) {
            f->change = UPD_IGNORED;
        } else {
            compare_file(p, f, rec, &was, &now, h);
        }
        if (f->change == UPD_CHANGED || f->change == UPD_NEW) {
            p->changed++;
            p->bytes += f->size;
        }
        if ((i & 31) == 31) progress(h, p, -1);
    }
    free(rec);
    debug(h, "read %d files, %d unchanged since the stat cache last read them", p->read_files,
          now.n - p->read_files);
    if (p->read_files || now.n != was.n) sc_write(&now, h);
    sc_free(&was);
    sc_free(&now);
    say(h, "compared %d files%s: %d to fetch", p->count, p->verified ? ", every one read" : "",
        p->changed);
    find_stale(p, h);
    // ALREADY AT THIS MANIFEST: it becomes the record, which is how a
    // machine with none (or an older one) gets its baseline.
    if (!p->changed && !p->removals && !p->staged_for_boot && !p->kernel_blocked)
        write_record(p, h);
    progress(h, p, -1);
    return 0;
}

// ---- fetching ---------------------------------------------------------------

struct fetch_ctx {
    int fd;
    struct upd_plan *p;
    struct upd_file *f;
    int idx;
    const struct upd_hooks *h;
    const struct uhash_alg *alg;
    union uhash_ctx crc;
    uint64_t next_report;
};

static int fetch_sink(void *ctx, const void *data, size_t len) {
    struct fetch_ctx *c = ctx;
    if (cancelled(c->h)) return -1;
    if (c->f->got + len > c->f->size) return -1;   // more than the manifest promised
    const char *s = data;
    size_t left = len;
    while (left) {
        long w = write(c->fd, s, left);
        if (w <= 0) return -1;
        s += w;
        left -= (size_t)w;
    }
    c->alg->update(&c->crc, data, len);
    c->f->got += len;
    c->p->done_bytes += len;
    if (c->f->got >= c->next_report || c->f->got == c->f->size) {
        c->next_report = c->f->got + 32768;
        progress(c->h, c->p, c->idx);
    }
    return 0;
}

static int fetch_one(struct upd_plan *p, int idx, const struct upd_hooks *h) {
    struct upd_file *f = &p->files[idx];
    char tmp[UPD_PATH_MAX + 8];
    staged_name(f, tmp, sizeof tmp);
    if (mkdir_parents(f->path) != 0 || mkdir_parents(tmp) != 0) {
        problem(h, "%s: cannot create its directory", f->path);
        return -1;
    }

    struct fetch_ctx c;
    char url[UPD_URL_MAX + UPD_PATH_MAX + 8];
    snprintf(url, sizeof url, "%s/files%s", p->base, f->src);
    struct uhttp_request req;
    int rc = -1;
    // A FAILED TRANSFER IS TRIED ONCE MORE, from the first byte. On the
    // ASUS about one add in two lost one file of a few hundred to "cannot
    // connect ... connection reset by peer" -- which this stack reports
    // when a connect's deadline passes with no acceptable SYN-ACK -- that
    // never reached the server's log, and the retry worked. Why no answer
    // came is NOT established. An ANSWER (a status, a bad crc) is final.
    for (int attempt = 0; attempt < 2; attempt++) {
        memset(&c, 0, sizeof c);
        c.fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
        if (c.fd < 0) { problem(h, "%s: cannot write %s", f->path, tmp); return -1; }
        c.p = p; c.f = f; c.idx = idx; c.h = h;
        c.alg = uhash_find("crc32");
        c.alg->init(&c.crc);
        p->done_bytes -= f->got;
        f->got = 0;
        f->status = UPD_FETCHING;
        progress(h, p, idx);
        memset(&req, 0, sizeof req);
        req.url = url;
        req.read_timeout_ms = UPD_READ_TIMEOUT_MS;
        req.sink = fetch_sink;
        req.sink_ctx = &c;
        rc = uhttp_fetch(&req);
        close(c.fd);
        debug(h, "GET %s -> %d, %llu bytes", url, req.status, (unsigned long long)f->got);
        if (rc == 0 || attempt || cancelled(h)) break;
        problem(h, "%s: fetch failed: %s -- retrying once", f->path, req.err);
    }

    unsigned char d[UHASH_DIGEST_MAX];
    c.alg->final(&c.crc, d);
    uint32_t got_crc = ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 8) | d[3];
    const char *why = 0;
    char buf[sizeof req.err + 32];
    if (cancelled(h)) why = "cancelled";
    else if (rc != 0) { snprintf(buf, sizeof buf, "fetch failed: %s", req.err); why = buf; }
    else if (req.status != 200) { snprintf(buf, sizeof buf, "server answered %d", req.status); why = buf; }
    else if (f->got != f->size) why = "size does not match the manifest";
    else if (got_crc != f->crc) why = "crc32 does not match the manifest";
    if (why) {
        unlink(tmp);
        f->status = UPD_FAILED;
        problem(h, "%s: %s", f->path, why);
        progress(h, p, idx);
        return -1;
    }
    f->status = UPD_STAGED;
    per_file(h, "%s: %llu bytes, crc %u ok", f->path, (unsigned long long)f->size, got_crc);
    progress(h, p, idx);
    return 0;
}

// ---- committing -------------------------------------------------------------

static int is_kernel(const struct upd_file *f) {
    return (f->flags & (UPD_F_KERNEL | UPD_F_KERNEL_GZ)) != 0;
}

static int wanted(const struct upd_file *f) {
    return f->change == UPD_CHANGED || f->change == UPD_NEW;
}

static void discard_staged(struct upd_plan *p) {
    char tmp[UPD_PATH_MAX + 8];
    for (int i = 0; i < p->count; i++) {
        struct upd_file *f = &p->files[i];
        if (!wanted(f) || (f->status != UPD_STAGED && f->status != UPD_AT_BOOT)) continue;
        staged_name(f, tmp, sizeof tmp);
        unlink(tmp);
        f->status = UPD_QUEUED;
    }
}

// Did this boot come from the previous-kernel entry (base/ubootcfg.h)?
static int booted_previous(void) {
    static char cmd[4096];
    return ubootcfg_cmdline(cmd, sizeof cmd) >= 0 && ubootcfg_previous_booted(cmd);
}

// `src` copied to `dst`, which must then match the manifest's crc. 0, or
// -1 with `dst` gone.
static int copy_checked(const char *src, const char *dst, const struct upd_file *f) {
    static unsigned char buf[32768];
    int in = open(src, O_RDONLY);
    int out = in >= 0 ? open(dst, O_WRONLY | O_CREAT | O_TRUNC) : -1;
    long n = -1;
    if (out >= 0) {
        while ((n = read(in, buf, sizeof buf)) > 0) {
            long w = 0;
            for (long off = 0; off < n; off += w)
                if ((w = write(out, buf + off, (size_t)(n - off))) <= 0) { n = -1; break; }
            if (n < 0) break;
        }
    }
    if (in >= 0) close(in);
    if (out >= 0) close(out);
    uint32_t crc;
    if (n != 0 || file_crc(dst, &crc) != 0 || crc != f->crc) { unlink(dst); return -1; }
    return 0;
}

// The running kernel is moved to kernel.old, then the new one takes its name:
// two renames, and a cut between them leaves no kernel.bin -- which GRUB's
// `set fallback` turns into a boot of kernel.old with nobody at the menu.
// (A copy would close that, for a third kernel's room on /boot.)
//
// WHICH KERNEL IS KEPT DEPENDS ON WHICH ONE IS RUNNING. Normally kernel.bin
// is, and it becomes kernel.old. After a rescue boot kernel.old is the one
// that works: it stays, and the kernel.bin that sent the machine there is
// what is replaced -- rotating it would delete the only good kernel.
static int install_kernel_rw(struct upd_file *f, const struct upd_hooks *h, int previous) {
    char tmp[UPD_PATH_MAX + 8];
    snprintf(tmp, sizeof tmp, "%s%s", KERNEL_PATH, UPDATE_STAGED_SUFFIX);
    if (!previous) unlink(KERNEL_OLD);   // room first: kernel.bin is running and stays
    if (copy_checked(UPD_KERNEL_STAGED, tmp, f) != 0) {
        problem(h, "kernel: could not copy it into %s intact -- not installing", tmp);
        return -1;
    }
    if (previous) {
        if (rename(tmp, KERNEL_PATH) != 0) {   // replaces: one kernel.bin or the other
            problem(h, "kernel: could not put %s in place -- GRUB falls back to %s", tmp, KERNEL_OLD);
            return -1;
        }
        say(h, "kernel: installed; this boot runs the previous kernel, so %s is kept and the "
               "kernel that sent it there is replaced", KERNEL_OLD);
        return 0;
    }
    if (sys_rename(KERNEL_PATH, KERNEL_OLD) != 0) {
        unlink(tmp);
        problem(h, "kernel: could not keep the running kernel as %s -- not installing", KERNEL_OLD);
        return -1;
    }
    if (sys_rename(tmp, KERNEL_PATH) != 0) {
        sys_rename(KERNEL_OLD, KERNEL_PATH);   // put the running one back
        problem(h, "kernel: could not rename %s into place", tmp);
        return -1;
    }
    say(h, "kernel: installed; the running kernel is kept as %s", KERNEL_OLD);
    return 0;
}

// grub.cfg gains the previous-kernel word and `set fallback` first
// (ubootcfg_save() opens its own /boot window), then /boot is writable
// for the copy and the renames only.
static int install_kernel(struct upd_file *f, const struct upd_hooks *h, int previous) {
    if (ubootcfg_load(&g_cfg, GRUB_CFG) == 0 && ubootcfg_previous_missing(&g_cfg) > 0) {
        const char *why = 0;
        if (ubootcfg_add_previous(&g_cfg) < 0) why = g_cfg.why;
        else if (ubootcfg_save(&g_cfg, GRUB_CFG, &why) == 0) why = 0;
        else if (!why) why = "?";
        if (why) {
            problem(h, "kernel: could not give %s its previous-kernel fallback (%s) -- not installing",
                GRUB_CFG, why);
            return -1;
        }
        say(h, "kernel: %s now falls back to the previous kernel by itself", GRUB_CFG);
    }
    if (boot_mount(1) != 0) {
        problem(h, "kernel: could not mount /boot read-write -- not installing");
        return -1;
    }
    int rc = install_kernel_rw(f, h, previous);
    sys_sync();
    boot_mount(0);
    if (rc == 0) unlink(UPD_KERNEL_STAGED);
    return rc;
}

// ---- one run at a time ------------------------------------------------------

static int g_lock_fd = -1;

// Released by closing the descriptor, or by the process exiting -- so a
// crashed run never leaves the lock held. Only this descriptor may be
// open on the file: closing ANY descriptor on it drops a POSIX lock.
static int lock_take(struct upd_plan *p, const struct upd_hooks *h) {
    mkdir_parents(UPD_LOCK_PATH);
    int fd = open(UPD_LOCK_PATH, O_RDWR | O_CREAT);
    if (fd < 0) { set_error(p, h, "cannot open " UPD_LOCK_PATH); return -1; }
    struct flock fl;
    memset(&fl, 0, sizeof fl);
    fl.l_type = F_WRLCK;
    fl.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETLK, &fl) == 0) { g_lock_fd = fd; return 0; }
    struct flock who = fl;
    int pid = fcntl(fd, F_GETLK, &who) == 0 && who.l_type != F_UNLCK ? (int)who.l_pid : 0;
    close(fd);
    char msg[96];
    if (pid) snprintf(msg, sizeof msg, "another update is running (pid %d) -- wait for it to finish", pid);
    else snprintf(msg, sizeof msg, "another update is running -- wait for it to finish");
    set_error(p, h, msg);
    return -1;
}

static void lock_drop(void) {
    if (g_lock_fd >= 0) close(g_lock_fd);
    g_lock_fd = -1;
}

// ---- room for it ------------------------------------------------------------

struct vol_need { char point[64]; uint64_t free, need, freed; };

// The mounted volume `path` lies on: the longest point prefixing it.
static struct vol_need *vol_of(struct vol_need *v, int n, const char *path) {
    struct vol_need *best = 0;
    size_t bl = 0;
    for (int i = 0; i < n; i++) {
        size_t l = strlen(v[i].point);
        int under = !strcmp(v[i].point, "/") ||
                    (!strncmp(path, v[i].point, l) && (path[l] == '/' || !path[l]));
        if (under && l >= bl) { best = &v[i]; bl = l; }
    }
    return best;
}

// ROOM FOR THE NEW FILES BESIDE THE OLD ONES, checked before anything is
// fetched: each is staged next to the file it replaces, so a volume needs
// the whole new size free (rounded to a block, plus a margin). The kernel
// is staged on the root and then copied to /boot, where an ordinary
// install frees kernel.old first. NULL, or why not.
static const char *space_refusal(const struct upd_plan *p, int kernel, int previous) {
    static char why[200];
    struct vol_need *v = 0;
    int n = 0, cap = 0;
    struct query_fsinfo fs;
    for (int i = 0; sys_query_record(QUERY_FSINFO, i, &fs, sizeof fs) > 0; i++) {
        if (!(fs.flags & QUERY_FS_MOUNTED) || !fs.total_bytes) continue;
        if (n == cap) {
            int nc = cap ? cap * 2 : 8;
            struct vol_need *g = realloc(v, (size_t)nc * sizeof *v);
            if (!g) { free(v); return 0; }   // cannot tell: the fetch finds out
            v = g;
            cap = nc;
        }
        memset(&v[n], 0, sizeof v[n]);
        snprintf(v[n].point, sizeof v[n].point, "%s", fs.point);
        v[n].free = fs.total_bytes > fs.used_bytes ? fs.total_bytes - fs.used_bytes : 0;
        n++;
    }
    for (int i = 0; i < p->count; i++) {
        const struct upd_file *f = &p->files[i];
        if (!wanted(f)) continue;
        uint64_t sz = (f->size + 4095) & ~4095ull;
        struct vol_need *at = vol_of(v, n, is_kernel(f) ? UPD_KERNEL_STAGED : f->path);
        if (at) at->need += sz;
    }
    if (kernel >= 0) {
        struct vol_need *b = vol_of(v, n, KERNEL_PATH);
        uint64_t old = 0;
        if (b) {
            b->need += (p->files[kernel].size + 4095) & ~4095ull;
            if (!previous && exists(KERNEL_OLD, &old) == 1) b->freed += old;
        }
    }
    const char *refusal = 0;
    for (int i = 0; i < n && !refusal; i++) {
        uint64_t need = v[i].need > v[i].freed ? v[i].need - v[i].freed : 0;
        if (!v[i].need || need + (1u << 20) <= v[i].free) continue;
        char a[16], b[16];
        human_size_iec(a, sizeof a, need + (1u << 20));
        human_size_iec(b, sizeof b, v[i].free);
        snprintf(why, sizeof why, "not enough room on %s: the update needs %s there and %s is free",
                 v[i].point, a, b);
        refusal = why;
    }
    free(v);
    return refusal;
}

// DURABLE BEFORE IT RETURNS: the kernel's rename follows at once, and
// FAT32 makes that durable by itself -- a cut with the list still in the
// cache booted the new kernel over the old userland. And no EMPTY list (a
// kernel-only set): while one exists every later update is refused.
static int write_pending(struct upd_plan *p, const struct upd_hooks *h) {
    mkdir_parents(UPDATE_PENDING_PATH);
    int fd = open(UPDATE_PENDING_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) { problem(h, "cannot write %s", UPDATE_PENDING_PATH); return -1; }
    int lines = 0;
    for (int i = 0; i < p->count; i++) {
        struct upd_file *f = &p->files[i];
        if ((!wanted(f) && f->change != UPD_REMOVE) || is_kernel(f)) continue;
        lines++;
        char minus = UPDATE_REMOVE_PREFIX;
        if ((f->change == UPD_REMOVE && write(fd, &minus, 1) != 1) ||
            write(fd, f->path, strlen(f->path)) < 0 || write(fd, "\n", 1) != 1) {
            close(fd);
            unlink(UPDATE_PENDING_PATH);
            problem(h, "cannot write %s", UPDATE_PENDING_PATH);
            return -1;
        }
    }
    close(fd);
    if (!lines) unlink(UPDATE_PENDING_PATH);
    sys_sync();
    return 0;
}

static int apply_run(struct upd_plan *p, const struct upd_hooks *h);

// A module the running kernel has loaded: its code is in the kernel, which
// a soft restart keeps, so replacing the file needs the machine restarted.
static int loaded_module(const char *path) {
    const char *base = strrchr(path, '/');
    size_t n = base ? strlen(++base) : 0;
    if (strncmp(path, "/lib/modules/", 13) || n < 4 || strcmp(base + n - 3, ".ko")) return 0;
    struct query_module m;
    QUERY_FOREACH(QUERY_MODULE, m, i)
        if (strlen(m.name) == n - 3 && !strncmp(m.name, base, n - 3)) return 1;
    return 0;
}

static void mark_reboot_required(struct upd_plan *p, const struct upd_hooks *h) {
    int fd = open(UPDATE_REBOOT_REQUIRED_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    // WITHOUT IT a soft restart would put the new userland under the OLD
    // kernel: a failure of the update, not a note.
    if (fd < 0) {
        p->failed = 1;
        problem(h, "cannot write %s -- restart the computer, not the programs",
                UPDATE_REBOOT_REQUIRED_PATH);
        return;
    }
    close(fd);
    p->reboot_required = 1;
}

int upd_apply(struct upd_plan *p, const struct upd_hooks *h) {
    if (lock_take(p, h) != 0) { log_close(); return -1; }
    int rc = apply_run(p, h);
    log_close();
    lock_drop();
    return rc;
}

// THE FOLDERS THAT SHIP EMPTY, one `# dir <path>` each: a file line brings
// its own folder, so nothing else would make these. A comment to an updater
// from before them, which skips it. Made root's, 0755; `owners` gives a
// daemon's its own at the next boot. One that cannot be made is said and
// costs the update nothing.
static void make_dirs(const struct upd_plan *p, const struct upd_hooks *h) {
    for (const char *l = p->manifest; l && *l; ) {
        size_t len = strcspn(l, "\r\n");
        char dir[UPD_PATH_MAX];
        if (!strncmp(l, "# dir ", 6) && len - 6 < sizeof dir) {
            memcpy(dir, l + 6, len - 6);
            dir[len - 6] = '\0';
            if (take_path(dir) == 0 && strncmp(dir, "/boot/", 6) && !exists(dir, 0)) {
                if (mkdir_parents(dir) == 0 && mkdir(dir, 0755) == 0) say(h, "%s: folder made", dir);
                else problem(h, "%s: cannot create the folder", dir);
            }
        }
        l += len;
        l += strspn(l, "\r\n");
    }
}

static int apply_run(struct upd_plan *p, const struct upd_hooks *h) {
    p->done_bytes = 0;
    p->at_boot = 0;
    p->kernel_installed = 0;
    p->reboot_required = 0;
    p->failed = 0;
    p->error[0] = '\0';
    if (p->staged_for_boot) {
        set_error(p, h, "an update is already staged -- restart to finish it first");
        return -1;
    }
    if (p->kernel_blocked) {
        set_error(p, h, "the kernel cannot be updated on this machine (GRUB has no menu)");
        return -1;
    }

    // A LIBRARY, A FONT OR THE KERNEL MEANS THE WHOLE SET WAITS FOR THE
    // BOOT. A running process pages a library or a font in by PATH
    // (update_paged_by_path()), so replacing one under it mixes old and
    // new bytes; and a new kernel may change an ABI the new userland
    // already assumes. docs/design/update-design.md.
    int kernel = -1, libs = 0;
    for (int i = 0; i < p->count; i++) {
        struct upd_file *f = &p->files[i];
        // A stale library or font waits for the boot too: something may map it.
        if (f->change == UPD_REMOVE && update_paged_by_path(f->path)) libs++;
        if (!wanted(f)) continue;
        f->status = UPD_QUEUED;
        f->got = 0;
        if (is_kernel(f)) kernel = i;
        else if (update_paged_by_path(f->path)) libs++;
    }
    int at_boot = libs || kernel >= 0;
    int previous = kernel >= 0 && booted_previous();
    const char *full = space_refusal(p, kernel, previous);
    if (full) { set_error(p, h, full); return -1; }

    say(h, "fetching %d files", p->changed);
    for (int i = 0; i < p->count; i++) {
        if (!wanted(&p->files[i])) continue;
        if (cancelled(h) || fetch_one(p, i, h) != 0) {
            p->failed = 1;
            discard_staged(p);
            set_error(p, h, cancelled(h) ? "cancelled -- nothing was changed"
                                         : "a download failed -- nothing was changed");
            return -1;
        }
    }

    // Everything is here and verified: only folders and renames from now on.
    make_dirs(p, h);
    if (at_boot) {
        if (write_pending(p, h) != 0) {
            discard_staged(p);
            set_error(p, h, "could not record the update for the next boot");
            return -1;
        }
        for (int i = 0; i < p->count; i++)
            if ((wanted(&p->files[i]) || p->files[i].change == UPD_REMOVE) &&
                !is_kernel(&p->files[i])) p->files[i].status = UPD_AT_BOOT;
        p->at_boot = 1;
        say(h, "staged %d file%s for the next boot (%s)", p->changed - (kernel >= 0),
            p->changed - (kernel >= 0) == 1 ? "" : "s",
            libs ? "a library or font is in the set" : "the kernel is in the set");
    } else {
        char tmp[UPD_PATH_MAX + 8];
        for (int i = 0; i < p->count; i++) {
            struct upd_file *f = &p->files[i];
            if (!wanted(f)) continue;
            staged_name(f, tmp, sizeof tmp);
            if (sys_rename2(tmp, f->path, RENAME2_REPLACE) == 0) {
                f->status = UPD_INSTALLED;
            } else {
                f->status = UPD_FAILED;
                p->failed = 1;
                problem(h, "%s: could not rename into place (%s kept)", f->path, tmp);
            }
            progress(h, p, i);
        }
        for (int i = 0; i < p->count; i++) {
            struct upd_file *f = &p->files[i];
            if (f->change != UPD_REMOVE) continue;
            if (unlink(f->path) == 0) {
                f->status = UPD_REMOVED;
                per_file(h, "%s: removed -- no longer shipped", f->path);
            } else {
                f->status = UPD_FAILED;
                p->failed = 1;
                problem(h, "%s: could not remove", f->path);
            }
            progress(h, p, i);
        }
    }
    if (kernel >= 0) {
        struct upd_file *f = &p->files[kernel];
        if (install_kernel(f, h, previous) == 0) {
            f->status = UPD_INSTALLED;
            p->kernel_installed = 1;
        } else {
            // THE STAGED USERLAND GOES TOO: applied at the next boot on
            // the OLD kernel, it is the mismatch the reboot exists to
            // avoid. install_kernel() has put the running one back.
            unlink(UPDATE_PENDING_PATH);
            discard_staged(p);
            p->at_boot = 0;
            f->status = UPD_FAILED;
            p->failed = 1;
            set_error(p, h, "the kernel could not be installed -- nothing was changed");
        }
        progress(h, p, kernel);
    }
    if (!p->failed && p->at_boot) {
        int module = 0;
        for (int i = 0; i < p->count && !module; i++)
            if (p->files[i].status == UPD_AT_BOOT) module = loaded_module(p->files[i].path);
        if (p->kernel_installed || module) mark_reboot_required(p, h);
    }
    if (!p->failed && !p->no_record) write_record(p, h);
    sys_sync();

    say(h, "done: %d file%s %s, %d stale %s%s", p->changed, p->changed == 1 ? "" : "s",
        p->at_boot ? "staged, restart to finish" : "updated", p->removals,
        p->at_boot ? "to remove at the restart" : "removed",
        p->failed ? ", with FAILURES (see above)" : "");
    progress(h, p, -1);
    return p->failed ? -1 : 0;
}

// ---- adding a component back ----------------------------------------------------

static int wanted_id(const char *id, const char *const *ids, int n) {
    for (int i = 0; i < n && id[0]; i++)
        if (!strcmp(ids[i], id)) return 1;
    return 0;
}

// THIS MACHINE'S BUILD's manifest from the channel at `base`, parsed into
// `p`. 0, or -1 with p->error (and build_gone).
static int fetch_build(const char *base, struct upd_plan *p, const struct upd_hooks *h, const char *what) {
    upd_plan_free(p);
    memset(p, 0, sizeof *p);
    char commit[24];
    upd_machine_commit(commit, sizeof commit);
    snprintf(p->from, sizeof p->from, "%s", base);
    size_t fl = strlen(p->from);
    while (fl && p->from[fl - 1] == '/') p->from[--fl] = '\0';
    snprintf(p->base, sizeof p->base, "%s/builds/%s", p->from, commit);
    say(h, "%s at this machine's build, %s: %s", what, commit, p->base);

    char url[UPD_URL_MAX + 32];
    url_for(p, "/manifest", url, sizeof url);
    struct growbuf b = { 0 };
    struct uhttp_request req;
    memset(&req, 0, sizeof req);
    req.url = url;
    req.read_timeout_ms = UPD_READ_TIMEOUT_MS;
    req.sink = grow_sink;
    req.sink_ctx = &b;
    int mrc = uhttp_fetch(&req);
    debug(h, "GET %s -> %d%s%s", url, req.status, mrc ? ", " : "", mrc ? req.err : "");
    if (mrc != 0 || req.status != 200 || !b.p) {
        char msg[sizeof req.err + 160];
        if (req.status == 404) {
            // A build the server pruned, or never had: adding from another
            // build would put two builds in one machine.
            p->build_gone = 1;
            snprintf(msg, sizeof msg, "the server no longer has this machine's build (%s) -- "
                     "update first, then add it", commit);
        } else if (req.status) {
            snprintf(msg, sizeof msg, "the server answered %d for %s", req.status, url);
        } else {
            snprintf(msg, sizeof msg, "could not fetch %s: %s", url, req.err[0] ? req.err : "no data");
        }
        free(b.p);
        set_error(p, h, msg);
        return -1;
    }
    int rc = parse_manifest(p, b.p, h);
    free(b.p);
    if (rc != 0) { set_error(p, h, "the build's manifest lists no files"); return -1; }
    return 0;
}

// WHERE AN ADD FETCHES: `base` when the caller names one (--from); else
// the channel this machine's build came from -- the record's `# from`,
// written by the update that installed it -- and only then the configured
// server and channel, which may since name a channel that never had this
// build (the ASUS: updated from main with --from, configured for dev).
// Trying both is safe: the route is keyed by the build's commit, so a
// server answers with this machine's build or with a 404.
static int fetch_own_build(const char *base, struct upd_plan *p, const struct upd_hooks *h, const char *what) {
    if (base) return fetch_build(base, p, h, what);
    static char rec[UPD_URL_MAX], server[UPD_URL_MAX], conf[UPD_URL_MAX + 32], err[200];
    static struct upd_channels chs;   // static: the ring-3 frame budget is 2 KiB
    int have = upd_machine_source(rec, sizeof rec);
    if (have && fetch_build(rec, p, h, what) == 0) return 0;
    upd_server_get(server, sizeof server);
    if (upd_resolve(server, NULL, conf, sizeof conf, &chs, err, sizeof err) != 0) {
        if (have) return -1;          // the record's own error stands
        upd_plan_free(p);
        memset(p, 0, sizeof *p);
        set_error(p, h, err);
        return -1;
    }
    size_t cl = strlen(conf);
    while (cl && conf[cl - 1] == '/') conf[--cl] = '\0';
    if (have && !strcmp(conf, rec)) return -1;
    if (have) say(h, "trying the configured server instead: %s", conf);
    return fetch_build(conf, p, h, what);
}

int upd_component_check(const char *base, struct upd_plan *p, const struct upd_hooks *h) {
    if (lock_take(p, h) != 0) return -1;
    log_open();
    int rc = fetch_own_build(base, p, h, "checking");
    if (rc == 0) say(h, "the server has this machine's build: %d files", p->count);
    log_close();
    lock_drop();
    return rc;
}

static int add_run(const char *base, const char *const *ids, int n, struct upd_plan *p,
                   const struct upd_hooks *h) {
    if (fetch_own_build(base, p, h, "adding") != 0) return -1;
    comp_load();
    tag_untagged(p);
    for (int k = 0; k < n; k++) {
        int lines = 0;
        for (int i = 0; i < p->count; i++) lines += !strcmp(p->files[i].component, ids[k]);
        if (!lines) {
            char msg[96];
            snprintf(msg, sizeof msg, "%s is not in this machine's build", ids[k]);
            set_error(p, h, msg);
            return -1;
        }
    }
    for (int i = 0; i < p->count; i++) {
        struct upd_file *f = &p->files[i];
        uint64_t size = 0;
        uint32_t crc;
        if (!wanted_id(f->component, ids, n)) { f->change = UPD_IGNORED; continue; }
        int e = exists(f->path, &size);
        if (e == 2) f->change = UPD_IGNORED;
        else if (!e) f->change = UPD_NEW;
        else if (size != f->size || file_crc(f->path, &crc) != 0 || crc != f->crc) f->change = UPD_CHANGED;
        else f->change = UPD_SAME;
        if (f->change == UPD_CHANGED || f->change == UPD_NEW) {
            p->changed++;
            p->bytes += f->size;
        }
    }
    say(h, "%d file%s to fetch, %llu bytes", p->changed, p->changed == 1 ? "" : "s",
        (unsigned long long)p->bytes);
    // The update's own refusal holds: files staged for a restart are a
    // NEWER build, and a component added now would be the older one.
    p->staged_for_boot = exists(UPDATE_PENDING_PATH, 0) == 1;
    p->no_record = 1;          // the record is the update's: this build's whole manifest
    if (apply_run(p, h) != 0) return -1;
    for (int k = 0; k < n; k++)
        if (ucomponent_state_set(ids[k], 0) != 0) {
            set_error(p, h, "the files are back, but " UCOMPONENT_STATE " could not be written");
            return -1;
        }
    say(h, "added %d component%s%s", n, n == 1 ? "" : "s", p->at_boot ? " -- restart to finish" : "");
    return 0;
}

int upd_component_add(const char *base, const char *const *ids, int n, struct upd_plan *p,
                      const struct upd_hooks *h) {
    if (lock_take(p, h) != 0) return -1;
    log_open();
    int rc = add_run(base, ids, n, p, h);
    log_close();
    lock_drop();
    return rc;
}

void upd_plan_free(struct upd_plan *p) {
    free(p->files);
    free(p->manifest);
    free(p->notes);
    for (int i = 0; i < p->note_count; i++) free(p->note[i].text);
    free(p->note);
    p->note = 0;
    p->note_count = 0;
    p->manifest = 0;
    p->notes = 0;
    p->files = 0;
    p->count = 0;
}

// ---- the server address -------------------------------------------------------

char *upd_server_get(char *out, size_t cap) {
    if (!usetting_get(UPD_SETTING, out, cap) || !out[0]) snprintf(out, cap, "%s", DEFAULT_SERVER);
    return out;
}

int upd_recent(char out[][UPD_URL_MAX], int max) {
    FILE *fp = fopen(UPD_RECENT_PATH, "r");
    if (!fp) return 0;
    int n = 0;
    while (n < max && fgets(out[n], UPD_URL_MAX, fp)) {
        size_t len = strlen(out[n]);
        while (len && (out[n][len - 1] == '\n' || out[n][len - 1] == '\r')) out[n][--len] = '\0';
        if (len) n++;
    }
    fclose(fp);
    return n;
}

int upd_server_set(const char *url) {
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) return -1;
    int r = usetting_set(UPD_SETTING, url);
    if (r != SETTING_SAVED && r != SETTING_UNSAVED) return -1;

    static char recent[UPD_RECENT_MAX][UPD_URL_MAX];
    int n = upd_recent(recent, UPD_RECENT_MAX);
    mkdir_parents(UPD_RECENT_PATH);
    FILE *fp = fopen(UPD_RECENT_PATH, "w");
    if (!fp) return 0;
    fprintf(fp, "%s\n", url);
    int kept = 1;
    for (int i = 0; i < n && kept < UPD_RECENT_MAX; i++) {
        if (!strcmp(recent[i], url)) continue;
        fprintf(fp, "%s\n", recent[i]);
        kept++;
    }
    fclose(fp);
    return 0;
}

// ---- channels ------------------------------------------------------------------

char *upd_channel_get(char *out, size_t cap) {
    if (!usetting_get(UPD_CHANNEL_SETTING, out, cap)) out[0] = '\0';
    return out;
}

int upd_channel_set(const char *id) {
    int r = usetting_set(UPD_CHANNEL_SETTING, id);
    return (r == SETTING_SAVED || r == SETTING_UNSAVED) ? 0 : -1;
}

int upd_show_internal(void) {
    char v[8] = "";
    if (usetting_get(UPD_INTERNAL_SETTING, v, sizeof v) && !strcmp(v, "on")) return 1;
    return strstr(SAUNAOS_VERSION, "-") != NULL;   // a -dev build lists its own channel
}

// One tab-separated field into `out`, advancing `*s` past it.
static void field(char **s, char *out, size_t cap) {
    char *t = strchr(*s, '\t');
    size_t n = t ? (size_t)(t - *s) : strlen(*s);
    snprintf(out, cap, "%.*s", (int)n, *s);
    *s = t ? t + 1 : *s + n;
}

// The list's text into `chs`; the aliases (`alias stable main`) into
// `alias`/`target`, one of them, for upd_resolve()'s migration.
// Empty, the array kept for the next list.
static void chs_reset(struct upd_channels *c) {
    c->count = 0;
    c->dflt = c->chosen = -1;
}

static int parse_channels(char *text, struct upd_channels *chs, char *alias, char *target, size_t acap) {
    char dflt[24] = "";
    chs_reset(chs);
    if (alias) alias[0] = target[0] = '\0';
    char *save = 0;
    for (char *l = strtok_r(text, "\n", &save); l; l = strtok_r(0, "\n", &save)) {
        size_t len = strlen(l);
        if (len && l[len - 1] == '\r') l[--len] = '\0';
        if (l[0] == '#' || !l[0]) continue;
        if (!strncmp(l, "default ", 8)) { snprintf(dflt, sizeof dflt, "%s", l + 8); continue; }
        if (!strncmp(l, "alias ", 6)) {
            if (alias && sscanf(l + 6, "%23s %23s", alias, target) != 2) alias[0] = '\0';
            (void)acap;
            continue;
        }
        if (!strchr(l, '\t')) continue;
        if (!UGROW(chs->ch, chs->cap, chs->count + 1)) {
            fprintf(stderr, "update: out of memory at channel %d, the rest not listed\n", chs->count + 1);
            break;
        }
        struct upd_channel *c = &chs->ch[chs->count];
        memset(c, 0, sizeof *c);
        char flags[32];
        char *s = l;
        field(&s, c->id, sizeof c->id);
        field(&s, c->title, sizeof c->title);
        field(&s, flags, sizeof flags);
        field(&s, c->version, sizeof c->version);
        field(&s, c->built, sizeof c->built);
        field(&s, c->desc, sizeof c->desc);
        if (!c->id[0]) continue;
        c->internal = strstr(flags, "internal") != NULL;
        if (!strcmp(c->version, "-")) c->version[0] = '\0';
        if (!strcmp(c->built, "-")) c->built[0] = '\0';
        if (!c->title[0]) snprintf(c->title, sizeof c->title, "%s", c->id);
        chs->count++;
    }
    for (int i = 0; i < chs->count; i++)
        if (!strcmp(chs->ch[i].id, dflt)) chs->dflt = i;
    return chs->count > 0;
}

static int fetch_channels(const char *server, struct upd_channels *out, char *alias, char *target,
                          char *err, size_t errcap) {
    char url[UPD_URL_MAX + 16];
    snprintf(url, sizeof url, "%s/channels", server);
    struct growbuf b = { 0 };
    struct uhttp_request req;
    memset(&req, 0, sizeof req);
    req.url = url;
    req.read_timeout_ms = UPD_READ_TIMEOUT_MS;
    req.sink = grow_sink;
    req.sink_ctx = &b;
    int rc = uhttp_fetch(&req);
    chs_reset(out);
    if (rc != 0 || !req.status) {
        snprintf(err, errcap, "could not fetch %s: %s", url, req.err[0] ? req.err : "no answer");
        free(b.p);
        return -1;
    }
    int ok = req.status == 200 && b.p && parse_channels(b.p, out, alias, target, UPD_URL_MAX);
    free(b.p);
    return ok ? 1 : 0;
}

int upd_channels_fetch(const char *server, struct upd_channels *out, char *err, size_t errcap) {
    char a[24], t[24];
    return fetch_channels(server, out, a, t, err, errcap);
}

static int find_channel(const struct upd_channels *chs, const char *id) {
    for (int i = 0; i < chs->count; i++)
        if (!strcmp(chs->ch[i].id, id)) return i;
    return -1;
}

int upd_resolve(const char *server_in, const char *channel, char *url, size_t cap,
                struct upd_channels *chs, char *err, size_t errcap) {
    char server[UPD_URL_MAX], want[24] = "", alias[24], target[24];
    snprintf(server, sizeof server, "%s", server_in);
    size_t sl = strlen(server);
    while (sl && server[sl - 1] == '/') server[--sl] = '\0';
    if (channel) snprintf(want, sizeof want, "%s", channel);
    else upd_channel_get(want, sizeof want);

    int got = fetch_channels(server, chs, alias, target, err, errcap);
    if (got < 0) return -1;
    if (got == 0) {
        // No list here. An address from before it names ONE channel
        // (".../stable"): if its parent lists that channel, or an alias
        // of it, the setting becomes the server and the channel.
        char *slash = strrchr(server, '/');
        int split = 0;
        if (slash && slash > server + 8 && !channel) {
            char parent[UPD_URL_MAX], seg[24];
            snprintf(seg, sizeof seg, "%s", slash + 1);
            snprintf(parent, sizeof parent, "%.*s", (int)(slash - server), server);
            static struct upd_channels up;   // static: the ring-3 frame budget is 2 KiB
            if (fetch_channels(parent, &up, alias, target, err, errcap) == 1) {
                const char *id = (alias[0] && !strcmp(seg, alias)) ? target : seg;
                if (find_channel(&up, id) >= 0) {
                    char cur[UPD_URL_MAX] = "";
                    upd_server_get(cur, sizeof cur);
                    if (!strcmp(cur, server_in) && upd_server_set(parent) == 0) upd_channel_set(id);
                    struct upd_channels t = *chs;   // swapped: each keeps an array
                    *chs = up;
                    up = t;
                    snprintf(server, sizeof server, "%s", parent);
                    snprintf(want, sizeof want, "%s", id);
                    split = 1;
                }
            }
        }
        if (!split) {
            chs->chosen = -1;
            snprintf(url, cap, "%s", server);
            return 0;
        }
    }
    int i = want[0] ? find_channel(chs, want) : -1;
    if (want[0] && i < 0 && alias[0] && !strcmp(want, alias)) i = find_channel(chs, target);
    if (i < 0) i = chs->dflt >= 0 ? chs->dflt : 0;
    // A channel this server no longer has: its default is checked, and
    // the setting is kept for a server that has it again.
    chs->chosen = i;
    snprintf(url, cap, "%s/%s", server, chs->ch[i].id);
    return 0;
}

// "0.6.0-dev" -> {0,6,0}, pre-release "dev". Missing parts are 0.
static void split_version(const char *v, long n[3], const char **pre) {
    n[0] = n[1] = n[2] = 0;
    *pre = "";
    for (int i = 0; i < 3 && *v; i++) {
        n[i] = strtol(v, (char **)&v, 10);
        if (*v == '.') v++;
        else break;
    }
    if (*v == '-') *pre = v + 1;
}

int upd_build_cmp(const char *va, const char *ba, const char *vb, const char *bb) {
    long na[3], nb[3];
    const char *pa, *pb;
    split_version(va, na, &pa);
    split_version(vb, nb, &pb);
    for (int i = 0; i < 3; i++)
        if (na[i] != nb[i]) return na[i] < nb[i] ? -1 : 1;
    if (!*pa != !*pb) return *pa ? -1 : 1;   // a release outranks its pre-release
    int c = strcmp(pa, pb);
    if (c) return c < 0 ? -1 : 1;
    if (!ba[0] || !bb[0]) return 0;
    c = strcmp(ba, bb);                     // "YYYY-MM-DD HH:MM" sorts as text
    return c < 0 ? -1 : c > 0 ? 1 : 0;
}

void upd_machine_build(char *ver, size_t vcap, char *built, size_t bcap) {
    ver[0] = built[0] = '\0';
    char *rec = read_whole(UPD_INSTALLED_PATH);
    if (rec) {
        for (char *l = rec; l && *l == '#'; ) {
            char *nl = strchr(l, '\n');
            size_t n = nl ? (size_t)(nl - l) : strlen(l);
            if (n > 10 && !strncmp(l, "# version ", 10)) snprintf(ver, vcap, "%.*s", (int)(n - 10), l + 10);
            else if (n > 8 && !strncmp(l, "# built ", 8)) snprintf(built, bcap, "%.*s", (int)(n - 8), l + 8);
            l = nl ? nl + 1 : 0;
        }
        free(rec);
    }
    if (!ver[0]) {
        struct query_version kv;
        if (sys_query_record(QUERY_VERSION, 0, &kv, sizeof kv) >= (int)sizeof kv)
            snprintf(ver, vcap, "%s", kv.version);
        else
            snprintf(ver, vcap, "%s", SAUNAOS_VERSION);
        built[0] = '\0';
    }
}
