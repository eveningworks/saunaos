// tar -- make, list and unpack a .tar or .tar.gz (base/utar.h), on disk or
// through a pipe. GNU tar's options for what they share, its old spelling
// (`tar czf`) included. Where each member goes is base/uunpack.h's.
#include "base/cmd.h"
#include "base/uarchive.h"
#include "base/uargs.h"
#include "base/ugrow.h"
#include "base/ufileop.h"
#include "base/umode.h"
#include "base/upartfile.h"
#include "base/upath.h"
#include "base/ustop.h"
#include "base/utar.h"
#include "base/uunpack.h"
#include "base/uwalk.h"
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int o_make, o_list, o_unpack, o_gzip, o_auto, o_verbose, o_keep, o_stdout;
static const char *o_file, *o_dir, *o_strip;
static const char **g_not;           // --exclude's patterns
static int g_nnot, g_not_cap;

static int add_exclude(const char *v) {
    if (!UGROW(g_not, g_not_cap, g_nnot + 1)) return -1;
    g_not[g_nnot++] = v;
    return 0;
}

// Two would mean "these names from here, those from there" to GNU tar.
static int one_dir(const char *v) { (void)v; static int seen; return seen++; }

static const struct uargs_opt OPTS[] = {
    { "create", 'c', 0, "make an archive of the FILEs", &o_make, 0, 0 },
    { "extract", 'x', 0, "unpack the archive, or the FILEs named", &o_unpack, 0, 0 },
    { "list", 't', 0, "list the archive, or the FILEs named", &o_list, 0, 0 },
    { "file", 'f', "ARCHIVE", "the archive; - or none is stdin or stdout", 0, &o_file, 0 },
    { "gzip", 'z', 0, "make it a .tar.gz (one that is read is recognised)", &o_gzip, 0, 0 },
    { "auto-compress", 'a', 0, "-z when ARCHIVE ends in .gz or .tgz", &o_auto, 0, 0 },
    { "verbose", 'v', 0, "name each file; with -t, all about it", &o_verbose, 0, 0 },
    { "directory", 'C', "DIR", "take the files from DIR, or unpack into it; once", 0, &o_dir, one_dir },
    { "exclude", 0, "PATTERN", "leave out names that match; may be repeated", 0, 0, add_exclude },
    { "keep-old-files", 'k', 0, "do not replace a file that exists", &o_keep, 0, 0 },
    { "to-stdout", 'O', 0, "write the files to stdout", &o_stdout, 0, 0 },
    { "strip-components", 0, "N", "drop the first N parts of each name", 0, &o_strip, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "tar",
    .usage = "-c [OPTION]... [-f ARCHIVE] FILE...\n-x [OPTION]... [-f ARCHIVE] [FILE]...\n-t [OPTION]... [-f ARCHIVE] [FILE]...",
    .summary = "Keep files and folders, with their dates and permissions, in one file.",
    .opts = OPTS,
    .notes = "  tar czf notes.tar.gz notes      tar tvf notes.tar.gz\n"
             "  tar xf notes.tar.gz -C /tmp     tar c notes | gzip > notes.tar.gz",
};

static int g_failed;
static FILE *g_names;                // where -v goes: stderr when stdout has the data

static void say(const char *what, const char *why) {
    fflush(stdout);
    cmd_fail_msg("tar", what, why);
    g_failed = 1;
}

// "tar czf x.tgz a" -- the first word without its '-', the letters' values
// taken from the words after it in turn -- as the spelling uargs reads.
static char **old_style(int *argc, char **argv) {
    if (*argc < 2 || argv[1][0] == '-' || !argv[1][0]) return argv;
    const char *w = argv[1];
    for (const char *c = w; *c; c++) if (!strchr("cxtfzavCkO", *c)) return argv;
    char **v = calloc((size_t)*argc + strlen(w) + 1, sizeof *v), *flags = calloc(strlen(w) + 1, 3);
    if (!v || !flags) return argv;
    int n = 0, from = 2;
    v[n++] = argv[0];
    for (const char *c = w; *c; c++, flags += 3) {
        flags[0] = '-';
        flags[1] = *c;
        v[n++] = flags;
        if ((*c == 'f' || *c == 'C') && from < *argc) v[n++] = argv[from++];
    }
    while (from < *argc) v[n++] = argv[from++];
    *argc = n;
    return v;
}

// A pattern takes a whole name, or a name's end from any '/', and with a
// folder everything in it: GNU tar's --exclude.
static int excluded(const char *name) {
    if (!g_nnot) return 0;
    char *n = strdup(name);
    int hit = 0;
    for (size_t end = 1; n && !hit; end++) {
        while (name[end - 1] && name[end] && name[end] != '/') end++;
        if (!name[end - 1]) break;
        n[end] = '\0';
        for (char *s = n; s && !hit; s = strchr(s, '/') ? strchr(s, '/') + 1 : 0)
            for (int i = 0; i < g_nnot && !hit; i++) hit = *s && !fnmatch(g_not[i], s, 0);
        if (!name[end]) break;
        n[end] = '/';
    }
    free(n);
    return hit;
}

// --- making ------------------------------------------------------------------

static struct utar_writer g_w;
static size_t g_root;
static const char *g_base;
static int g_fatal, g_added;

static void add(const char *path, const char *name, int is_dir) {
    char err[320];
    if (o_file && (upath_same(path, o_file) || upath_same(path, g_w.part))) return;   // the archive itself
    int rc = is_dir ? utar_add_dir(&g_w, name, path, err, sizeof err)
                    : utar_add_file(&g_w, name, path, ustop_progress, 0, err, sizeof err);
    if (!rc) {
        g_added++;
        if (o_verbose) fprintf(g_names, "%s%s\n", name, is_dir && name[strlen(name) - 1] != '/' ? "/" : "");
        return;
    }
    if (!ustop_now) say(0, err);
    // One that cannot be opened is left out; past its header the archive is cut.
    if (rc != -ENOENT && rc != -EACCES) g_fatal = 1;
}

static int walked(void *ctx, const char *path, const struct ulist_entry *e) {
    (void)ctx;
    char *name;
    if (asprintf(&name, "%s%s%s", g_base, g_base[strlen(g_base) - 1] == '/' ? "" : "/", path + g_root) < 0) {
        say(path, strerror(ENOMEM));
        g_fatal = 1;
        return -1;
    }
    int out = excluded(name);
    if (!out && e->is_dev) say(path, "not a file or a folder -- left out");
    else if (!out) add(path, name, e->is_dir);
    free(name);
    return g_fatal || ustop_now ? -1 : !out;
}

static void operand(const char *arg) {
    static int said;
    // A name is stored from below the root, and never climbs out of a folder.
    const char *name = arg;
    for (;;) {
        if (*name == '/') name++;
        else if (!strncmp(name, "../", 3)) name += 3;
        else break;
    }
    if (name != arg && !said) {
        fprintf(stderr, "tar: the leading '%s' of names is dropped\n", *arg == '/' ? "/" : "../");
        said = 1;
    }
    if (!*name || !strcmp(name, "..")) name = ".";
    if (!uarchive_name_safe(name)) { say(arg, "a name with '..' in it is not stored"); return; }
    char *path = o_dir && *arg != '/' ? upath_join(o_dir, arg) : strdup(arg), *n = strdup(name);
    if (!path || !n) { say(arg, strerror(ENOMEM)); free(path); free(n); return; }
    for (size_t l = strlen(path); l > 1 && path[l - 1] == '/'; ) path[--l] = '\0';
    for (size_t l = strlen(n); l > 1 && n[l - 1] == '/'; ) n[--l] = '\0';
    struct stat st;
    if (stat(path, &st) != 0) {
        say(arg, strerror(errno));
    } else if (!excluded(n)) {
        int is_dir = S_ISDIR(st.st_mode);
        if (is_dir || S_ISREG(st.st_mode)) add(path, n, is_dir);
        else say(arg, "not a file or a folder -- left out");
        if (is_dir && !g_fatal && !ustop_now) {
            static struct uwalk w;       // zeroed, and big for a frame
            g_base = n;
            g_root = strlen(path) + (strcmp(path, "/") ? 1 : 0);
            if (!uwalk_begin(&w, path)) say(arg, strerror(errno));
            else while (uwalk_step(&w, walked, 0)) {}
            if (w.nomem) say(arg, strerror(ENOMEM));
            if (w.unreadable || w.too_deep) say(arg, "not every folder in it could be read");
            uwalk_end(&w);
        }
    }
    free(path);
    free(n);
}

static int make(char **names, int n) {
    char err[320];
    if (!n) return uargs_error(&PROG, "no FILE named: an empty archive is not made");
    if (!o_file && isatty(1)) return uargs_error(&PROG, "an archive is not written to a terminal (-f names a file)");
    if (o_auto && o_file) o_gzip |= utar_kind_of(o_file) == UTAR_TGZ || utar_kind_of(o_file) == UTAR_GZ;
    g_names = o_file ? stdout : stderr;
    int rc = o_file ? utar_create_begin(&g_w, o_file, o_gzip, 0, err, sizeof err)
                    : utar_create_fd(&g_w, 1, o_gzip, 0, err, sizeof err);
    if (rc) { say(0, err); return 1; }
    for (int i = 0; i < n && !g_fatal && !ustop_now; i++) operand(names[i]);
    // NOTHING WENT IN -- a name mistyped -- and the archive that was there
    // stays: an empty one would take its place.
    if (!g_added && !g_fatal && !ustop_now) say(o_file, "nothing to put in it");
    if (g_fatal || ustop_now || !g_added) {
        utar_create_abort(&g_w);
        return ustop_now ? USTOP_STATUS : 1;
    }
    if (utar_create_end(&g_w, err, sizeof err)) say(0, err);
    return g_failed;
}

// --- listing and unpacking -------------------------------------------------------

static char **g_want;
static char *g_hit;                  // which of them named a member
static int g_nwant;
static struct uunpack g_to = { .prog = "tar" };

// A FILE asked for takes itself and, a folder, everything in it.
static int wanted(const char *name) {
    int yes = !g_nwant;
    for (int i = 0; i < g_nwant; i++) {
        const char *w = g_want[i];
        while (!strncmp(w, "./", 2)) w += 2;       // the names have none (base/utar.c)
        size_t n = strlen(w);
        while (n && w[n - 1] == '/') n--;
        if (n && (strncmp(name, w, n) || (name[n] && name[n] != '/'))) continue;
        g_hit[i] = 1;
        yes = 1;
    }
    return yes && !excluded(name);
}

static void print_entry(const struct utar_entry *e) {
    if (!o_verbose) { printf("%s\n", e->name); return; }
    char bits[10], when[32] = "", who[80], uid[16], gid[16];
    umode_string(e->mode, bits);
    time_t t = (time_t)e->mtime;
    struct tm tm;
    if (localtime_r(&t, &tm)) strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm);
    snprintf(uid, sizeof uid, "%u", e->uid);
    snprintf(gid, sizeof gid, "%u", e->gid);
    snprintf(who, sizeof who, "%s/%s", e->uname[0] ? e->uname : uid, e->gname[0] ? e->gname : gid);
    char kind = e->is_dir ? 'd' : e->type == '1' ? 'h' : e->type == '2' ? 'l' : e->type == '3' ? 'c'
              : e->type == '4' ? 'b' : e->type == '6' ? 'p' : '-';
    printf("%c%.9s %-17s %10llu %s %s%s%s\n", kind, bits, who, e->size, when, e->name,
           e->type == '1' ? " link to " : e->type == '2' ? " -> " : "", e->type == '1' || e->type == '2' ? e->link : "");
}

static int list_one(void *ctx, const struct utar_entry *e) {
    (void)ctx;
    if (wanted(e->name)) print_entry(e);
    return ustop_now;
}

static char *route(void *ctx, const struct utar_entry *e) {
    (void)ctx;
    if (!wanted(e->name)) return 0;
    if (o_stdout) {
        if (e->is_dir) return 0;
        if (o_verbose) fprintf(g_names, "%s\n", e->name);
        return strdup(e->name);
    }
    char *out = uunpack_to(&g_to, e->name, e->is_dir, e->mode, e->mtime);
    if (o_verbose && g_to.took) fprintf(g_names, "%s\n", e->name);
    return out;
}

// A hard link is made one, or -- on a volume that has none -- a copy.
// Nothing else here has a kind of file to become.
static int unpack_other(void *ctx, const struct utar_entry *e) {
    (void)ctx;
    if (!wanted(e->name)) return 0;
    if (e->type != '1' || o_stdout) {
        say(e->name, e->type == '2' ? "a symbolic link, which SaunaOS does not have -- skipped"
                     : e->type == '1' ? "a hard link has no bytes of its own -- skipped" : "not a file or a folder -- skipped");
        return 0;
    }
    const char *target = e->link;
    while (!strncmp(target, "./", 2)) target += 2;
    char *own = uunpack_path(&g_to, e->name), *from = own ? uunpack_path(&g_to, target) : 0;
    char *to = from ? uunpack_to(&g_to, e->name, 0, 0, 0) : 0, *beside = 0;
    if (own && !from) say(e->name, "the file it is a link to has no name left here -- skipped");
    free(own);
    if (to && !upath_same(from, to)) {
        static struct ufileop op;     // tens of KB: never a local
        struct ufileop_policy pol = { 0 };
        struct stat st;
        // Made beside `to` and renamed over it: the old file goes only when
        // the new one is there. What a volume without links answers is its
        // own (ramfs: EIO), so any refusal is a copy.
        int fd = stat(from, &st) == 0 ? upartfile_scratch(to, &beside) : -1;
        if (fd >= 0) { close(fd); unlink(beside); }
        if (stat(from, &st) != 0) say(e->name, "the file it is a link to is not here -- skipped");
        else if (fd < 0 || (link(from, beside) != 0 && ufileop_copy(from, beside, &op, &pol) != 0) ||
                 rename(beside, to) != 0) {
            say(e->name, strerror(errno));
            if (beside) unlink(beside);
        }
        else if (o_verbose) fprintf(g_names, "%s\n", e->name);
    }
    free(beside);
    free(from);
    free(to);
    return ustop_now;
}

static int read_archive(char **names, int n) {
    char err[320];
    if (!o_file && isatty(0)) return uargs_error(&PROG, "an archive is not read from a terminal (-f names a file)");
    g_names = o_stdout ? stderr : stdout;
    g_want = names;
    g_nwant = n;
    if (!(g_hit = calloc((size_t)n + 1, 1))) return 1;
    struct utar_opts o = { .from_fd = !o_file, .fd = 0, .other = o_list ? list_one : unpack_other,
                           .to_fd = o_stdout, .out_fd = 1, .no_sync = 1 };
    const char *path = o_file ? o_file : "standard input";
    int rc;
    if (o_list) {
        rc = utar_list(path, &o, list_one, 0, err, sizeof err);
    } else {
        struct stat st;
        if (o_dir && !o_stdout && (stat(o_dir, &st) != 0 || !S_ISDIR(st.st_mode))) {
            say(o_dir, "no such folder");
            return 1;
        }
        g_to.dir = o_dir;
        g_to.there = o_keep ? UUNPACK_KEEP : UUNPACK_REPLACE;
        g_to.strip = o_strip ? atoi(o_strip) : 0;
        rc = utar_extract_many(path, &o, route, 0, ustop_progress, 0, err, sizeof err);
        uunpack_end(&g_to);
    }
    if (ustop_now) return USTOP_STATUS;
    if (rc) say(0, err);
    for (int i = 0; !rc && i < n; i++) if (!g_hit[i]) say(names[i], "not in the archive");
    return g_failed || g_to.failed;
}

int main(int argc, char **argv) {
    struct uargs a;
    argv = old_style(&argc, argv);
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (!!o_make + !!o_list + !!o_unpack != 1) return uargs_error(&PROG, "one of -c, -x and -t says what to do");
    if (o_strip && (!*o_strip || strspn(o_strip, "0123456789") != strlen(o_strip) || strlen(o_strip) > 4))
        return uargs_error(&PROG, "--strip-components wants a number, not '%s'", o_strip);
    if (o_file && !strcmp(o_file, "-")) o_file = 0;
    ustop_catch();
    return o_make ? make(a.argv, a.argc) : read_archive(a.argv, a.argc);
}
