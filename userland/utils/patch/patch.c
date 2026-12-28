// patch -- make the changes a diff describes.
//
// The unified form only, with git's renames, modes, new and deleted files.
// Differs from GNU's on purpose: it never stops to ask (what it would ask
// about is skipped and said), and a broken patch is found before any file has
// been changed.
//
// A patch is somebody else's text naming files to write, so a name that leads
// out of the folder is never followed, and the right to do anything but read
// and write files is given up before the first line is read.
#include "patch.h"
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "base/uargs.h"
#include "base/uescape.h"
#include "base/ugrow.h"
#include "base/upath.h"
#include "base/ureplace.h"

static int o_reverse, o_forward, o_force, o_dry, o_backup, o_no_backup, o_empty, o_quiet, o_quiet2, o_unified;
static const char *o_strip, *o_input, *o_dir, *o_fuzz;

static const struct uargs_opt OPTS[] = {
    { "strip", 'p', "N", "leave out the first N folders of each name: 1 for git's a/ and b/", 0, &o_strip, 0 },
    { "input", 'i', "FILE", "read the patch from FILE, not standard input", 0, &o_input, 0 },
    { "directory", 'd', "DIR", "go to DIR first", 0, &o_dir, 0 },
    { "reverse", 'R', 0, "take the changes out again", &o_reverse, 0, 0 },
    { "dry-run", 0, 0, "say what would happen, and change nothing", &o_dry, 0, 0 },
    { "backup", 'b', 0, "keep each file as it was, as FILE.orig", &o_backup, 0, 0 },
    { "no-backup-if-mismatch", 0, 0, "without -b, keep no FILE.orig when a hunk did not fit exactly", &o_no_backup, 0, 0 },
    { "fuzz", 'F', "N", "at most N unchanged lines at a hunk's ends may differ (2)", 0, &o_fuzz, 0 },
    { "forward", 'N', 0, "pass over a patch that is in already (what it does anyway)", &o_forward, 0, 0 },
    { "force", 'f', 0, "do not look whether the patch is in already", &o_force, 0, 0 },
    { "remove-empty-files", 'E', 0, "remove a file the patch leaves empty", &o_empty, 0, 0 },
    { "quiet", 's', 0, "say only what went wrong", &o_quiet, 0, 0 },
    { "silent", 0, 0, "the same as --quiet", &o_quiet2, 0, 0 },
    { "unified", 'u', 0, "the patch is in the unified form (always so)", &o_unified, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "patch",
    .usage = "[OPTION]... [FILE [PATCH]]",
    .summary = "Make the changes in PATCH, or on standard input, which diff -u or git has written: to\n"
               "FILE, or to the files it names. Without -p, only the last part of a name counts.",
    .opts = OPTS,
    .notes = "A hunk that does not fit is saved in FILE.rej, and the rest is still done.\n"
             "Exit status: 0 when all of it went in, 1 when some did not, 2 on an error.\n"
             "  patch -p1 < fix.patch    patch -p1 --dry-run < fix.patch    patch -R -p1 < fix.patch",
};

void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fflush(stdout);
    fputs("patch: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(TROUBLE);
}

void no_memory(void) { die("out of memory"); }

static void *must(void *p) {
    if (!p) no_memory();
    return p;
}

static int g_status;

static __attribute__((format(printf, 1, 2))) void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

static char *shown(const char *name) {
    struct k_text t;
    uappend_grow(&t);
    uescape_name(&t, name);
    return must(uappend_take(&t));
}

static char *with(const char *path, const char *suffix) {
    struct k_text t;
    uappend_grow(&t);
    k_append(&t, "%s%s", path, suffix);
    return must(uappend_take(&t));
}

// --- the files -------------------------------------------------------------------------

// What this run has done to a file. A patch may come back to one it has changed
// already: a series of commits does.
struct touched {
    char *key;                      // its path, spelled one way
    int kept, rejected;             // FILE.orig and FILE.rej are this run's: the first file, every reject
    int pretend, gone;              // --dry-run, which writes nothing: what it would be by now
    char *data;
    size_t n;
    int had_been;                   // as it was before the diff being read, for git's copies
    char *was;
    size_t was_n;
    struct stat was_st;
};
static struct touched *g_touched;
static int g_ntouched, g_touched_cap;

static struct touched *touched(const char *path, int add) {
    char *key = must(upath_resolve("/", path));
    for (int i = 0; i < g_ntouched; i++) if (!strcmp(g_touched[i].key, key)) { free(key); return &g_touched[i]; }
    if (!add) { free(key); return 0; }
    if (!UGROW(g_touched, g_touched_cap, g_ntouched + 1)) no_memory();
    g_touched[g_ntouched] = (struct touched){ .key = key };
    return &g_touched[g_ntouched++];
}

static void put(char **to, size_t *to_n, const char *data, size_t n) {
    free(*to);
    *to = must(malloc(n + 1));
    if (n) memcpy(*to, data, n);
    *to_n = n;
}

static void pretend(const char *path, const char *data, size_t n, int gone) {
    struct touched *t = touched(path, 1);
    put(&t->data, &t->n, data, n);
    t->pretend = 1;
    t->gone = gone;
}

// Another diff starts: what a copy in it is made from is the files as they are now.
static void forget_what_was(void) {
    for (int i = 0; i < g_ntouched; i++) g_touched[i].had_been = 0;
}

static void remember_what_was(const char *path, const struct k_text *data, const struct stat *st) {
    struct touched *t = touched(path, 1);
    if (t->had_been) return;
    put(&t->was, &t->was_n, data->s, data->len);
    t->was_st = *st;
    t->had_been = 1;
}

// Is it there, and how large is it? `before`: before the diff being read.
static int find(const char *path, struct stat *st, int before) {
    struct touched *t = touched(path, 0);
    if (t && before && t->had_been) { *st = t->was_st; return 1; }
    if (t && t->pretend) {
        *st = (struct stat){ .st_mode = S_IFREG | 0644, .st_size = (off_t)t->n };
        return !t->gone;
    }
    return stat(path, st) == 0;
}

static void load(const char *path, struct k_text *out, int before) {
    struct touched *t = touched(path, 0);
    if (t && before && t->had_been) { if (t->was_n) k_append_n(out, t->was, t->was_n); return; }
    if (t && t->pretend) { if (t->n) k_append_n(out, t->data, t->n); return; }
    FILE *f = fopen(path, "r");
    if (!f || !uappend_stream(out, f)) die("%s: %s", path, strerror(errno));
    fclose(f);
}

static void make_folder_of(const char *path) {
    const char *slash = strrchr(path, '/');
    if (!slash || slash == path) return;
    char *dir = must(strndup(path, (size_t)(slash - path)));
    if (upath_mkdirs(dir, 0) != 0) die("%s: %s", dir, strerror(errno));
    free(dir);
}

// `st`: the file it takes the place of, or takes after; NULL for a new one.
// `mode` is git's, 0 when it said none: only whether the file can be run is
// taken from it, as git does.
static void store(const char *path, const char *data, size_t n, const struct stat *st, int mode) {
    if (o_dry) { pretend(path, data, n, 0); return; }
    char *tmp;
    make_folder_of(path);
    int fd = ureplace_begin(path, st, "patch", &tmp);
    if (fd < 0) die("%s: %s", path, strerror(errno));
    int why = 0;
    struct stat now;
    if (mode && fstat(fd, &now) == 0) {
        mode_t m = now.st_mode & 0777;
        m = mode & 0111 ? m | (m & 0444) >> 2 : m & ~(mode_t)0111;
        if (fchmod(fd, m) != 0 && errno != ENOTSUP) why = errno;
    }
    FILE *f = fdopen(fd, "w");
    if (!f) { why = errno; close(fd); }
    if (f && n && fwrite(data, 1, n, f) != n) why = errno;
    if (f && fclose(f) != 0 && !why) why = errno;
    if (why) { unlink(tmp); die("%s: %s", path, strerror(why)); }
    if (ureplace_end(tmp, path) != 0) die("%s: %s; its new text is in %s", path, strerror(errno), tmp);
    free(tmp);
}

// And the folders that leaves empty, as GNU's and git do.
static void drop(const char *path) {
    if (o_dry) { pretend(path, "", 0, 1); return; }
    if (unlink(path) != 0) die("%s: %s", path, strerror(errno));
    char *dir = must(strdup(path));
    for (char *slash; (slash = strrchr(dir, '/')) != 0 && slash != dir;) {
        *slash = '\0';
        const char *last = strrchr(dir, '/');
        last = last ? last + 1 : dir;
        if (!strcmp(last, ".") || !strcmp(last, "..") || rmdir(dir) != 0) break;    // never the folder we are in
    }
    free(dir);
}

// --- which file ------------------------------------------------------------------------

// The name without its first folders; NULL when it has not that many, or leads
// somewhere it must not.
static const char *stripped(const char *name, int strip) {
    if (!name) return 0;
    const char *p = name;
    if (strip < 0) {
        const char *slash = strrchr(name, '/');
        if (slash) p = slash + 1;
    }
    for (int i = 0; i < strip; i++) {
        p = strchr(p, '/');
        if (!p) return 0;
        while (*p == '/') p++;
    }
    int up = *p == '/';
    for (const char *q = p; *q && !up; q += strspn(q, "/")) {
        size_t n = strcspn(q, "/");
        up = n == 2 && !memcmp(q, "..", 2);
        q += n;
    }
    if (up) {
        char *s = shown(p);
        say("Ignoring potentially dangerous file name %s\n", s);
        free(s);
    }
    return up || !*p ? 0 : p;
}

static int parts(const char *p) {
    int n = 1;
    for (; *p; p++) n += *p == '/' && p[1] != '/';
    return n;
}

// Of two names a patch gives one file ("x.c.orig" and "x.c"), the plainer:
// fewer folders, then the shorter last part, then the shorter.
static const char *plainer(const char *a, const char *b) {
    if (!a || !b) return a ? a : b;
    const char *as = strrchr(a, '/'), *bs = strrchr(b, '/');
    size_t x[] = { (size_t)parts(a), strlen(as ? as + 1 : a), strlen(a) }, y[] = { (size_t)parts(b), strlen(bs ? bs + 1 : b), strlen(b) };
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] < y[i] ? a : b;
    return a;
}

static const char *target(const struct section *s, int strip) {
    const char *there = 0, *any = 0;
    struct stat st;
    for (int k = 0; k < NAMES; k++) {
        // As the patch has them, turned round or not: the first of two as good is taken.
        const char *written = s->name[k == INDEX ? k : o_reverse ? !k : k];
        if (k && written && s->name[o_reverse] && !strcmp(written, s->name[o_reverse])) continue;
        const char *name = stripped(written, strip);
        if (!name) continue;
        any = plainer(any, name);
        if (find(name, &st, 0)) there = plainer(there, name);
    }
    return there ? there : s->absent[OLD] || (s->nhunks == 1 && !s->hunk[0].an && !s->hunk[0].a) ? any : 0;
}

// --- one file's changes ----------------------------------------------------------------

static const char *hunks(int n) { return n == 1 ? "hunk" : "hunks"; }

static void reject_range(struct k_text *t, char mark, int from, int n) {
    if (n == 1) k_append(t, " %c%d", mark, from + 1);
    else k_append(t, " %c%d,%d", mark, n ? from + 1 : from, n);
}

// The hunks that did not go in, as a patch of their own. `result` is NULL when none was tried.
static void save_rejects(const struct section *s, const char *path, const struct result *result) {
    char *name = shown(path), *rej = with(path, ".rej");
    struct k_text t;
    uappend_grow(&t);
    k_append(&t, "--- %s\n+++ %s\n", name, name);
    for (int i = 0; i < s->nhunks; i++) {
        const struct hunk *h = &s->hunk[i];
        if (result && !result[i].failed) continue;
        int by = result ? result[i].grown : 0;       // to be put into the file as it is now
        k_append(&t, "@@");
        reject_range(&t, '-', h->a + by, h->an);
        reject_range(&t, '+', h->b + by, h->bn);
        k_append(&t, " @@%.*s\n", (int)h->where_len, h->where);
        for (int k = 0; k < h->n; k++) {
            k_append_n(&t, &h->line[k].op, 1);
            if (h->line[k].len) k_append_n(&t, h->line[k].s, h->line[k].len);
            k_append(&t, h->line[k].open ? "\n\\ No newline at end of file\n" : "\n");
        }
    }
    if (t.cut) no_memory();
    say(" -- saving rejects to file %s", rej);
    struct touched *file = touched(path, 1);
    if (file->rejected) {                  // after this run's own, which are still to be done too
        struct k_text all;
        uappend_grow(&all);
        load(rej, &all, 0);
        k_append_n(&all, t.s, t.len);
        if (all.cut) no_memory();
        uappend_free(&t);
        t = all;
    }
    file->rejected = 1;
    store(rej, t.s, t.len, 0, 0);
    uappend_free(&t);
    free(name);
    free(rej);
}

// None of it is done: `path` is where its hunks are saved, or NULL.
static void skip(const struct section *s, const char *path) {
    g_status = REJECTED;
    if (!s->nhunks) return;
    say("%d out of %d %s ignored", s->nhunks, s->nhunks, hunks(s->nhunks));
    if (path && !o_dry) save_rejects(s, path, 0);
    say("\n");
}

static void no_file(const struct patch *p, const struct section *s) {
    if (s->first < 0) say("the patch does not say which file it is for\n");
    else {
        say("can't find file to patch at input line %d\n"
            "Perhaps you used the wrong -p or --strip option?\n"
            "The text leading up to this was:\n--------------------------\n", s->last + 2);
        for (int i = s->first; i <= s->last; i++) say("|%.*s\n", (int)p->text.line[i].len, p->text.line[i].s);
        say("--------------------------\n");
    }
    say("No file to patch.  Skipping patch.\n");
    skip(s, 0);
}

static void report(const struct result *r, int n) {
    for (int i = 0; i < n; i++) {
        if (r[i].failed) { say("Hunk #%d FAILED at %d.\n", i + 1, r[i].at); continue; }
        if (o_quiet || (!r[i].fuzz && !r[i].offset)) continue;
        say("Hunk #%d succeeded at %d", i + 1, r[i].at);
        if (r[i].fuzz) say(" with fuzz %d", r[i].fuzz);
        if (r[i].offset) say(" (offset %d line%s)", r[i].offset, r[i].offset == 1 ? "" : "s");
        say(".\n");
    }
}

static void do_section(const struct patch *p, const struct section *s, const char *operand, int strip, int fuzz) {
    if (!s->follows) forget_what_was();
    if (s->link) {
        const char *written = s->name[NEW] ? s->name[NEW] : s->name[OLD] ? s->name[OLD] : "";
        char *name = shown(written);
        say("%s is a symbolic link or a submodule, and there are none here.  Skipping patch.\n", name);
        free(name);
        skip(s, 0);
        return;
    }
    // git's header lines alone, with nothing in them to do.
    if (!s->nhunks && !s->from && !s->mode[NEW] && !s->absent[OLD] && !s->absent[NEW] && !s->binary) return;
    struct stat st, there;
    int less = strip > 0 ? strip - 1 : strip;      // these have no a/ to leave out
    const char *from = operand ? operand : s->from ? stripped(s->from, less) : target(s, strip);
    const char *to = operand || !s->to ? from : stripped(s->to, less);
    int before = s->copy && !s->uncopy;
    int exists = from && find(from, &st, before), moved = from && to && strcmp(from, to) != 0;
    if (!from || !to || (!exists && !s->absent[OLD] && (s->from || s->nhunks != 1 || s->hunk[0].an))) {
        no_file(p, s);
        return;
    }
    char *name = shown(to), *old = shown(from);
    if (exists && !S_ISREG(st.st_mode)) {
        say("File %s is not a regular file.  Skipping patch.\n", old);
        skip(s, 0);
    } else if (s->binary && !s->nhunks) {
        say("File %s: a binary patch cannot be applied here.  Skipping patch.\n", name);
        g_status = REJECTED;
    } else if ((exists && s->absent[OLD] && st.st_size) || (moved && find(to, &there, 0))) {
        say("The next patch would create the file %s,\nwhich already exists!  Skipping patch.\n", name);
        skip(s, 0);
    } else {
        if (!o_quiet) {
            say("%s file %s", o_dry ? "checking" : "patching", name);
            if (moved) say(" (%s from %s)", s->copy ? "copied" : "renamed", old);
            say("\n");
        }
        struct k_text data, out;
        struct udiff_text in;
        uappend_grow(&data);
        uappend_grow(&out);
        if (exists) load(from, &data, before);
        if (!udiff_split(&in, data.s ? data.s : "", data.len)) no_memory();
        struct result *r = must(calloc((size_t)s->nhunks + 1, sizeof *r));
        int failed = patch_apply(s, &in, fuzz, !!o_force, &out, r);
        if (out.cut) no_memory();
        if (failed < 0) {
            say("%s patch detected!  Skipping patch.\n", o_reverse ? "Unreversed" : "Reversed (or previously applied)");
            skip(s, to);
        } else {
            report(r, s->nhunks);
            int inexact = failed;
            for (int i = 0; i < s->nhunks; i++) inexact |= r[i].fuzz || r[i].offset;
            if (failed < s->nhunks || !s->nhunks) {
                if (exists && !before) remember_what_was(from, &data, &st);
                // The first time only: after that the file is this patch's work.
                if (exists && !o_dry && (o_backup || (inexact && !o_no_backup)) && !touched(from, 1)->kept) {
                    char *orig = with(from, ".orig");
                    store(orig, data.s, data.len, &st, 0);
                    free(orig);
                }
                touched(to, 1)->kept = 1;
                int gone = !failed && (s->uncopy || (!out.len && (s->absent[NEW] || o_empty)));
                if (!gone) store(to, out.s, out.len, exists ? &st : 0, s->mode[NEW]);
                if (exists && (gone || (moved && !s->copy))) drop(from);
                if (!gone && !failed && s->absent[NEW]) {
                    say("Not deleting file %s as content differs from patch\n", name);
                    g_status = REJECTED;
                }
            }
            if (failed) {
                g_status = REJECTED;
                say("%d out of %d %s FAILED", failed, s->nhunks, hunks(s->nhunks));
                if (!o_dry) save_rejects(s, to, r);
                say("\n");
            }
        }
        free(r);
        udiff_free(&in);
        uappend_free(&data);
        uappend_free(&out);
    }
    free(name);
    free(old);
}

static int number(const char *v, const char *what) {
    char *e;
    long n = strtol(v, &e, 10);
    if (e == v || *e || n < 0 || n > 1000000) exit(uargs_error(&PROG, "not a number of %s: '%s'", what, v));
    return (int)n;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc > 2) return uargs_error(&PROG, "too many files: '%s'", a.argv[2]);
    if (a.argc == 2 && o_input) return uargs_error(&PROG, "two patches: '%s' and '%s'", o_input, a.argv[1]);
    int strip = o_strip ? number(o_strip, "folders") : -1, fuzz = o_fuzz ? number(o_fuzz, "lines") : 2;
    o_quiet |= o_quiet2;
    o_reverse = !!o_reverse;       // a flag holds its place among the options
    if (o_dir && chdir(o_dir) != 0) die("%s: %s", o_dir, strerror(errno));
    if (pledge("stdio rpath wpath cpath", 0) != 0) die("cannot give up its rights: %s", strerror(errno));

    const char *input = a.argc == 2 ? a.argv[1] : o_input;
    FILE *f = input && strcmp(input, "-") ? fopen(input, "r") : stdin;
    struct k_text data;
    uappend_grow(&data);
    if (!f || !uappend_stream(&data, f)) die("%s: %s", input ? input : "standard input", strerror(errno));
    if (f != stdin) fclose(f);
    struct patch p;
    patch_read(&p, data.s ? data.s : "", data.len, o_reverse);
    // Taken out last one first: a series may have changed one file several times.
    for (int i = 0; i < p.n; i++) do_section(&p, &p.section[o_reverse ? p.n - 1 - i : i], a.argc ? a.argv[0] : 0, strip, fuzz);
    if (fflush(stdout) != 0 || ferror(stdout)) die("standard output: %s", strerror(errno));
    return g_status;
}
