// mktemp -- MAKE a new file or folder with a name nobody has, and print it.
//
// Made, not only named: a name checked and then opened can be taken in
// between (mkstemp()). Only its owner may open it.
#include "base/uargs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int o_dir, o_quiet, o_dry;
static const char *o_in;

static const struct uargs_opt OPTS[] = {
    { "directory", 'd', 0, "make a folder, not a file", &o_dir, 0, 0 },
    { "tmpdir", 'p', "DIR", "make it in DIR", 0, &o_in, 0 },
    { "dry-run", 'u', 0, "only print a free name -- another program may take it first", &o_dry, 0, 0 },
    { "quiet", 'q', 0, "say nothing when it fails", &o_quiet, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "mktemp",
    .usage = "[OPTION]... [TEMPLATE]",
    .summary = "Make a new, empty file only you can open, and print its name.",
    .opts = OPTS,
    .notes = "TEMPLATE ends in XXXXXX, which is replaced. Without one the file is tmp.XXXXXX in\n"
             "$TMPDIR, or in /tmp.\n"
             "  f=$(mktemp)    d=$(mktemp -d)    mktemp build.XXXXXX",
};

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc > 1) return uargs_error(&PROG, "too many templates");
    const char *t = a.argc ? a.argv[0] : "tmp.XXXXXX", *in = o_in;
    size_t n = strlen(t);
    if (n < 6 || strcmp(t + n - 6, "XXXXXX")) return uargs_error(&PROG, "the template must end in XXXXXX: '%s'", t);
    if (o_in && t[0] == '/') return uargs_error(&PROG, "with -p the template cannot be a whole path: '%s'", t);
    if (!in && !a.argc) {
        in = getenv("TMPDIR");
        if (!in || !*in) in = "/tmp";
    }
    size_t cap = (in ? strlen(in) + 1 : 0) + n + 1;
    char *path = malloc(cap);
    if (!path) { fprintf(stderr, "mktemp: out of memory\n"); return 1; }
    snprintf(path, cap, "%s%s%s", in ? in : "", in && in[strlen(in) - 1] != '/' ? "/" : "", t);

    umask(077);   // nobody else's from the moment it is there (mkstemp() can only chmod it after)
    int ok;
    if (o_dry) {
        ok = *mktemp(path) != '\0';
    } else if (o_dir) {
        ok = mkdtemp(path) != 0;
    } else {
        int fd = mkstemp(path);
        ok = fd >= 0;
        if (ok) close(fd);
    }
    if (!ok) {
        if (!o_quiet) fprintf(stderr, "mktemp: %s%s%s: %s\n", in ? in : "", in ? "/" : "", t, strerror(errno));
        return 1;
    }
    puts(path);
    return 0;
}
