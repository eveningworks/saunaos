// rmdir -- remove empty folders. Only empty ones: `rm -r` is the tool
// that deletes contents, and keeping the two apart is the point.
#include "base/uargs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int o_parents, o_verbose, o_ignore;

static const struct uargs_opt OPTS[] = {
    { "parents", 'p', 0, "remove each parent too, while it becomes empty: rmdir -p a/b/c", &o_parents, 0, 0 },
    { "ignore-fail-on-non-empty", 0, 0, "say nothing of a folder left because it is not empty", &o_ignore, 0, 0 },
    { "verbose", 'v', 0, "name each folder removed", &o_verbose, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "rmdir",
    .usage = "[OPTION]... DIRECTORY...",
    .summary = "Remove each DIRECTORY, which must be empty.",
    .opts = OPTS,
};

static int not_empty(int e) { return e == ENOTEMPTY || e == EEXIST; }

static int remove_one(const char *p) {
    if (rmdir(p) == 0) {
        if (o_verbose) printf("rmdir: removed directory '%s'\n", p);
        return 0;
    }
    int e = errno;
    if (o_ignore && not_empty(e)) return 1;
    fprintf(stderr, "rmdir: %s: %s\n", p, strerror(e));
    return -1;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 1) return uargs_error(&PROG, "missing operand");
    int failed = 0;
    for (int i = 0; i < a.argc; i++) {
        int r = remove_one(a.argv[i]);
        if (r < 0) failed = 1;
        if (r || !o_parents) continue;
        char *p = strdup(a.argv[i]);
        if (!p) { perror("rmdir"); return 1; }
        for (;;) {
            size_t n = strlen(p);
            while (n > 1 && p[n - 1] == '/') p[--n] = 0;
            char *s = strrchr(p, '/');
            if (!s) break;
            while (s > p && s[-1] == '/') s--;
            if (s == p) break;   // up to the root: never removed
            *s = 0;
            r = remove_one(p);
            if (r < 0) failed = 1;
            if (r) break;
        }
        free(p);
    }
    return failed;
}
