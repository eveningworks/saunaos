// chmod -- change a file's permission bits, GNU coreutils' way: an octal
// or symbolic MODE (base/umode.h), -R, -v/-c, -f and --reference.
//
// A MODE MAY START WITH '-' (`chmod -w f`), which an option parser
// reads as an option: main() takes such an argument out before uargs
// sees the rest, as GNU's chmod does.
//
// The syscall is skipped when the mode would not change, so -c reports
// only real changes and an unchanged file costs no write.
#include "base/uargs.h"
#include "base/umode.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int o_recursive, o_verbose, o_changes, o_quiet;
static const char *o_reference;

static const struct uargs_opt OPTS[] = {
    { "recursive", 'R', 0, "change folders and everything in them", &o_recursive, 0, 0 },
    { "verbose", 'v', 0, "say what was done to each file", &o_verbose, 0, 0 },
    { "changes", 'c', 0, "like -v, but only for files that changed", &o_changes, 0, 0 },
    { "silent", 'f', 0, "say nothing about files that could not be changed", &o_quiet, 0, 0 },
    { "quiet", 0, 0, "the same as -f", &o_quiet, 0, 0 },
    { "reference", 0, "RFILE", "give each FILE RFILE's mode instead of a MODE", 0, &o_reference, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "chmod",
    .usage = "[OPTION]... MODE[,MODE]... FILE...\n[OPTION]... OCTAL-MODE FILE...\n[OPTION]... --reference=RFILE FILE...",
    .summary = "Change the permission bits of each FILE to MODE.",
    .opts = OPTS,
    .notes = "MODE is octal (755) or [ugoa]*[-+=][rwxXst]*, or a copy of one class (g=u),\n"
             "several joined by commas. With no u, g, o or a, the umask limits the change.\n"
             "  chmod u+x run.sh    chmod -R a+rX share    chmod go-w,o+t /srv/drop",
};

static mode_t g_umask;
static const char *g_spec;     // the MODE, or NULL with --reference
static mode_t g_ref_mode;
static int g_failed;

static void say(const char *path, mode_t old, mode_t new_mode) {
    char a[10], b[10];
    umode_string(new_mode, b);
    if (old == new_mode) {
        if (o_verbose) printf("mode of '%s' retained as %04o (%s)\n", path, (unsigned)new_mode, b);
        return;
    }
    if (!o_verbose && !o_changes) return;
    umode_string(old, a);
    printf("mode of '%s' changed from %04o (%s) to %04o (%s)\n", path, (unsigned)old, a,
           (unsigned)new_mode, b);
}

static void change(const char *path, const struct stat *st) {
    mode_t old = st->st_mode & 07777, new_mode = g_ref_mode;
    if (g_spec) umode_apply(g_spec, old, S_ISDIR(st->st_mode), g_umask, &new_mode);
    if (new_mode != old && chmod(path, new_mode) != 0) {
        g_failed = 1;
        if (o_quiet) return;
        // ENOTSUP is the FILESYSTEM's answer, not this file's: there is
        // nothing to retry, so it is named rather than folded in.
        if (errno == ENOTSUP)
            fprintf(stderr, "chmod: %s: this filesystem stores no permission bits\n", path);
        else
            fprintf(stderr, "chmod: changing permissions of '%s': %s\n", path, strerror(errno));
        return;
    }
    say(path, old, new_mode);
}

// Pre-order, as GNU's: a folder is changed before its contents, and an
// entry the LISTING calls a symlink is neither changed nor followed.
static void walk(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        g_failed = 1;
        if (!o_quiet) fprintf(stderr, "chmod: cannot access '%s': %s\n", path, strerror(errno));
        return;
    }
    change(path, &st);
    if (!o_recursive || !S_ISDIR(st.st_mode)) return;
    DIR *d = opendir(path);
    if (!d) {
        g_failed = 1;
        if (!o_quiet) fprintf(stderr, "chmod: cannot read folder '%s': %s\n", path, strerror(errno));
        return;
    }
    size_t plen = strlen(path);
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || e->d_type == DT_LNK) continue;
        size_t n = plen + 1 + strlen(e->d_name) + 1;
        char *child = malloc(n);
        if (!child) { fprintf(stderr, "chmod: out of memory\n"); g_failed = 1; break; }
        snprintf(child, n, "%s%s%s", path, plen && path[plen - 1] == '/' ? "" : "/", e->d_name);
        walk(child);
        free(child);
    }
    closedir(d);
}

// `-w`, `-x,g+r`, `-rwx`: a MODE, not options (GNU's set of letters).
static int dash_mode(const char *s) {
    if (s[0] != '-' || !s[1] || s[1] == '-') return 0;
    for (const char *p = s + 1; *p; p++)
        if (!strchr("rwxXstugoa,+-=", *p)) return 0;
    return 1;
}

int main(int argc, char **argv) {
    // GNU's chmod exits 1 for a usage error too, not 2.
    const char *dashed = 0;
    for (int i = 1; i < argc && strcmp(argv[i], "--"); i++) {
        if (!dash_mode(argv[i])) continue;
        dashed = argv[i];
        for (int j = i; j < argc; j++) argv[j] = argv[j + 1];
        argc--;
        break;
    }
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status ? 1 : 0;
    g_umask = umask(0);
    umask(g_umask);

    int first = 0;
    if (o_reference) {
        struct stat st;
        if (dashed) { uargs_error(&PROG, "cannot combine mode and --reference options"); return 1; }
        if (stat(o_reference, &st) != 0) {
            fprintf(stderr, "chmod: failed to get attributes of '%s': %s\n", o_reference, strerror(errno));
            return 1;
        }
        g_ref_mode = st.st_mode & 07777;
    } else if (dashed) {
        g_spec = dashed;
    } else {
        if (a.argc < 1) { uargs_error(&PROG, "missing operand"); return 1; }
        g_spec = a.argv[first++];
    }
    mode_t check;
    if (g_spec && umode_apply(g_spec, 0, 0, 0, &check) != 0) {
        uargs_error(&PROG, "invalid mode: '%s'", g_spec);
        return 1;
    }
    if (first >= a.argc) {
        if (g_spec) uargs_error(&PROG, "missing operand after '%s'", g_spec);
        else uargs_error(&PROG, "missing operand");
        return 1;
    }
    for (int i = first; i < a.argc; i++) walk(a.argv[i]);
    return g_failed;
}
