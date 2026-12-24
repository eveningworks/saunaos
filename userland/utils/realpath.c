// realpath -- the whole path of a file: absolute, with no "." or "..".
//
// THERE ARE NO SYMLINKS HERE, so this is only the path's own arithmetic
// (kpath.h) and a question to the disk about what exists.
#include "base/uargs.h"
#include <errno.h>
#include <kpath.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int o_exist, o_missing, o_quiet;

static const struct uargs_opt OPTS[] = {
    { "canonicalize-existing", 'e', 0, "every part of the path must exist", &o_exist, 0, 0 },
    { "canonicalize-missing", 'm', 0, "no part of the path needs to exist", &o_missing, 0, 0 },
    { "quiet", 'q', 0, "say nothing about a path that does not exist", &o_quiet, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "realpath",
    .usage = "[OPTION]... PATH...",
    .summary = "Print each PATH in full, from /, with no . or .. in it. All but its last part must exist.",
    .opts = OPTS,
    .notes = "  realpath ../notes.txt    cd $(realpath .)",
};

static char g_cwd[PATH_MAX], g_out[PATH_MAX], g_scratch[KPATH_SCRATCH_FOR(PATH_MAX)];

static int resolve(const char *path) {
    struct kpath_scratch sc = { g_scratch, sizeof g_scratch };
    if (!*path) return ENOENT;
    if (!k_path_resolve(g_cwd, path, g_out, sizeof g_out, &sc)) return ENAMETOOLONG;
    struct stat st;
    if (o_missing > o_exist) return 0;   // the later of the two wins
    if (stat(g_out, &st) == 0) return 0;
    if (o_exist || errno != ENOENT) return errno;
    char *slash = strrchr(g_out, '/');
    if (slash == g_out) return 0;        // its folder is /
    *slash = '\0';
    int rc = stat(g_out, &st) != 0 ? errno : S_ISDIR(st.st_mode) ? 0 : ENOTDIR;
    *slash = '/';
    return rc;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (!a.argc) return uargs_error(&PROG, "no path given");
    if (!getcwd(g_cwd, sizeof g_cwd)) { fprintf(stderr, "realpath: %s\n", strerror(errno)); return 1; }
    int bad = 0;
    for (int i = 0; i < a.argc; i++) {
        int e = resolve(a.argv[i]);
        if (!e) { puts(g_out); continue; }
        if (!o_quiet) fprintf(stderr, "realpath: %s: %s\n", a.argv[i], strerror(e));
        bad = 1;
    }
    return bad;
}
