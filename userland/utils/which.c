// which -- the program a command name runs.
//
// THE SHELL'S OWN LOOKUP, upath_find_program() (base/upath.h), so the
// answer is the file tosh would start -- not a second search that could
// disagree with it. A shell builtin (cd, export) is no file and is not
// found here.
#include "base/uargs.h"
#include "base/upath.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int o_all, o_silent;

static const struct uargs_opt OPTS[] = {
    { "all", 'a', 0, "print every match on the search list, not only the first", &o_all, 0, 0 },
    { "silent", 's', 0, "print nothing; only the exit status says", &o_silent, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "which",
    .usage = "[OPTION]... COMMAND...",
    .summary = "Print the path of the program each COMMAND runs.",
    .opts = OPTS,
    .notes = "Exit status: 0 when every COMMAND was found, 1 when one was not.",
};

static int exists(const char *p) {
    int fd = open(p, O_RDONLY);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 1) return uargs_error(&PROG, "missing operand");
    int missing = 0;
    for (int i = 0; i < a.argc; i++) {
        const char *name = a.argv[i];
        int found = 0;
        if (o_all && !strchr(name, '/')) {
            for (int d = 0; d < upath_dir_count(); d++) {
                char *p = upath_join(upath_dir(d), name);
                if (!p) { perror("which"); return 2; }
                if (exists(p)) {
                    found = 1;
                    if (!o_silent) puts(p);
                }
                free(p);
            }
        } else {
            char *p;
            int r = upath_find_program(name, &p);
            if (r < 0) {
                fprintf(stderr, "which: %s: %s\n", name, strerror(errno));
                return 2;
            }
            if (r > 0 && strchr(name, '/') && !exists(p)) r = 0;
            if (r > 0) {
                found = 1;
                if (!o_silent) puts(p);
                free(p);
            }
        }
        if (!found) missing = 1;
    }
    return missing;
}
