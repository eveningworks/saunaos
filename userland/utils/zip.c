// zip -- put files and folders into a .zip (base/uzip.h), a new one or one
// that is there: its other members are carried over as they are, and the
// whole is renamed into place, so a failure leaves the old archive alone.
#include "base/cmd.h"
#include "base/uarchive.h"
#include "base/uargs.h"
#include "base/ugrow.h"
#include "base/ugzcmd.h"
#include "base/upath.h"
#include "base/ustop.h"
#include "base/uwalk.h"
#include "base/uzip.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int o_tree, o_flat, o_quiet, o_store, o_fast, o_best;

static const struct uargs_opt OPTS[] = {
    { "recurse-paths", 'r', 0, "take folders, and everything in them", &o_tree, 0, 0 },
    { "junk-paths", 'j', 0, "store each file by its name alone, without its folders", &o_flat, 0, 0 },
    { "quiet", 'q', 0, "do not name each file", &o_quiet, 0, 0 },
    { "store", '0', 0, "do not compress", &o_store, 0, 0 },
    { "fast", '1', 0, "pack fast; -2 to -8 lie between, -6 the default", &o_fast, 0, 0 },
    { "best", '9', 0, "pack small", &o_best, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "zip",
    .usage = "[OPTION]... ARCHIVE FILE...",
    .summary = "Put each FILE into ARCHIVE. One that exists is added to: a member with\n"
               "the same name is replaced, the others stay.",
    .opts = OPTS,
    .notes = "  zip notes.zip a.txt b.txt      zip -r photos.zip Pictures\n"
             "ARCHIVE gets .zip when its name has no dot.",
};

struct item { char *path, *name; int is_dir, old, skip; };

static struct item *g_item;
static int g_n, g_cap, g_failed;
static struct item **g_by_name;      // sorted, for zip_drop()
static char *g_zip;
static size_t g_root;                // where a walked path's name under its operand starts
static const char *g_base;           // ...and what goes before it

static void say(const char *what, const char *why) {
    fflush(stdout);
    cmd_fail_msg("zip", what, why);
    g_failed = 1;
}

// `name` as it is stored: no leading "/", "./" or "../".
static const char *stored(const char *name) {
    for (;;) {
        if (*name == '/') name++;
        else if (!strncmp(name, "./", 2)) name += 2;
        else if (!strncmp(name, "../", 3)) name += 3;
        else return name;
    }
}

// Takes `path` in as `name`. Whether it can be READ is found out here:
// once the old member is dropped it is too late to say no.
static void take(const char *path, const char *name, int is_dir) {
    if (upath_same(path, g_zip)) return;   // the archive itself
    if (o_flat) {
        if (is_dir) return;
        const char *s = strrchr(name, '/');
        if (s) name = s + 1;
    }
    if (!name[0] || !strcmp(name, ".") || !strcmp(name, "..")) return;
    if (!uarchive_name_safe(name)) { say(path, "a name with '..' in it is not stored"); return; }
    if (!is_dir) {
        int fd = open(path, O_RDONLY);
        if (fd < 0) { say(path, strerror(errno)); return; }
        close(fd);
    }
    char *n = 0, *p = strdup(path);
    size_t l = strlen(name);
    if (!p || asprintf(&n, "%s%s", name, is_dir && name[l - 1] != '/' ? "/" : "") < 0 ||
        !UGROW(g_item, g_cap, g_n + 1)) {
        say(path, strerror(ENOMEM));
        exit(1);
    }
    g_item[g_n++] = (struct item){ .path = p, .name = n, .is_dir = is_dir };
}

static int walked(void *ctx, const char *path, const struct ulist_entry *e) {
    (void)ctx;
    char *name;
    if (asprintf(&name, "%s%s%s", g_base, g_base[0] ? "/" : "", path + g_root) < 0) { say(path, strerror(ENOMEM)); return -1; }
    if (e->is_dev) say(path, "not a file or a folder -- left out");
    else take(path, name, e->is_dir);
    free(name);
    return ustop_now ? -1 : 1;
}

static void operand(const char *arg) {
    struct stat st;
    char *path = strdup(arg);
    if (!path) { say(arg, strerror(ENOMEM)); return; }
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/') path[--n] = '\0';
    if (stat(path, &st) != 0) {
        say(arg, strerror(errno));
    } else if (S_ISREG(st.st_mode)) {
        take(path, stored(path), 0);
    } else if (!S_ISDIR(st.st_mode)) {
        say(arg, "not a file or a folder -- left out");
    } else if (!o_tree) {
        say(arg, "is a folder (use -r)");
    } else {
        g_base = stored(path);
        if (!strcmp(g_base, ".") || !strcmp(g_base, "..")) g_base = "";
        if (g_base[0]) take(path, g_base, 1);
        g_root = n + (strcmp(path, "/") ? 1 : 0);
        static struct uwalk w;       // zeroed, and big for a frame
        if (!uwalk_begin(&w, path)) say(arg, strerror(errno));
        else while (uwalk_step(&w, walked, 0)) {}
        if (w.nomem) say(arg, strerror(ENOMEM));
        if (w.unreadable || w.too_deep) say(arg, "not every folder in it could be read");
        uwalk_end(&w);
    }
    free(path);
}

static int by_name(const void *a, const void *b) {
    const struct item *x = *(struct item *const *)a, *y = *(struct item *const *)b;
    int c = strcmp(x->name, y->name);
    return c ? c : x < y ? -1 : x > y;       // the one named first stays first
}

static int find_name(const void *key, const void *el) {
    return strcmp(key, (*(struct item *const *)el)->name);
}

// A member of the old archive that is about to be added again.
static int zip_drop(void *ctx, const char *name) {
    (void)ctx;
    struct item **it = bsearch(name, g_by_name, (size_t)g_n, sizeof *g_by_name, find_name);
    if (it) (*it)->old = 1;
    return it != 0;
}

// Two files for one name is a mistake (-j does it); one named twice is not.
static int sort_names(void) {
    if (!(g_by_name = malloc(sizeof *g_by_name * (size_t)g_n))) { say(0, strerror(ENOMEM)); return -1; }
    for (int i = 0; i < g_n; i++) g_by_name[i] = &g_item[i];
    qsort(g_by_name, (size_t)g_n, sizeof *g_by_name, by_name);
    int kept = 0;
    for (int i = 0; i < g_n; i++) {
        struct item *it = g_by_name[i], *was = kept ? g_by_name[kept - 1] : 0;
        if (was && !strcmp(was->name, it->name)) {
            if (!it->is_dir && !upath_same(was->path, it->path)) {
                say(it->path, "would be stored under a name another file has");
                return -1;
            }
            it->skip = 1;
            continue;
        }
        g_by_name[kept++] = it;
    }
    for (int i = kept; i < g_n; i++) g_by_name[i] = g_by_name[kept - 1];   // still sorted
    return 0;
}

int main(int argc, char **argv) {
    struct uargs a;
    int digit = ugzcmd_level(&argc, argv);
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 1) return uargs_error(&PROG, "which archive?");
    if (a.argc < 2) return uargs_error(&PROG, "which files?");
    if (digit < 0) digit = o_store ? 0 : o_best > o_fast ? 9 : o_fast ? 1 : 6;
    const char *base = strrchr(a.argv[0], '/');
    base = base ? base + 1 : a.argv[0];
    if (asprintf(&g_zip, "%s%s", a.argv[0], strchr(base, '.') ? "" : ".zip") < 0)
        return 1;
    ustop_catch();
    for (int i = 1; i < a.argc; i++) operand(a.argv[i]);
    if (!g_n) { say(g_zip, "nothing to put in it"); return 1; }
    if (sort_names() != 0) return 1;

    char err[320];
    static struct uzip_writer w;
    int rc = uzip_create_begin(&w, g_zip, err, sizeof err);
    if (rc) { say(0, err); return 1; }
    if (access(g_zip, F_OK) == 0) rc = uzip_copy_from(&w, g_zip, zip_drop, 0, err, sizeof err);
    for (int i = 0; !rc && i < g_n; i++) {
        struct item *it = &g_item[i];
        if (it->skip) continue;
        rc = it->is_dir ? uzip_add_dir(&w, it->name, it->path, err, sizeof err)
                        : uzip_add_file(&w, it->name, it->path, ugzcmd_depth(digit), ustop_progress, 0, err, sizeof err);
        if (rc || o_quiet) continue;
        unsigned long size, packed;
        uzip_added(&w, &size, &packed);
        printf("%s: %s", it->old ? "updating" : "  adding", it->name);
        if (packed < size) printf(" (deflated %lu%%)\n", 100 - (unsigned long)(100ull * packed / size));
        else printf(" (stored)\n");
        if (ustop_now) rc = -EINTR;
    }
    if (rc) uzip_create_abort(&w);
    else rc = uzip_create_end(&w, err, sizeof err);
    if (ustop_now && rc) return USTOP_STATUS;
    if (rc) { say(0, err); return 1; }
    return g_failed;
}
