// file -- what each file is, from its content (media/ufilemagic.h), not
// its name.
#include "base/uargs.h"
#include "base/uwcwidth.h"
#include "base/uutf8.h"
#include "media/ufilemagic.h"
#include <stdio.h>
#include <string.h>

static int o_brief;

static const struct uargs_opt OPTS[] = {
    { "brief", 'b', 0, "do not print the file names", &o_brief, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "file",
    .usage = "[OPTION]... FILE...",
    .summary = "Say what each FILE is, from what is in it rather than from its name.",
    .opts = OPTS,
    .notes = "Exit status: 0, or 1 when a file could not be read.\n"
             "  file photo.jpg    file /bin/*    file -b notes",
};

static int cells(const char *s) {
    int w = 0, len;
    for (; *s; s += len) w += uwcwidth(uutf8_decode(s, -1, &len));
    return w;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (!a.argc) return uargs_error(&PROG, "no file given");
    int wide = 0, bad = 0;
    for (int i = 0; i < a.argc; i++) if (cells(a.argv[i]) > wide) wide = cells(a.argv[i]);
    for (int i = 0; i < a.argc; i++) {
        char what[192];
        int rc = ufilemagic(a.argv[i], what, sizeof what);
        if (rc) {
            fprintf(stderr, "file: %s: %s\n", a.argv[i], strerror(-rc));
            bad = 1;
        } else if (o_brief) {
            printf("%s\n", what);
        } else {
            printf("%s: %*s%s\n", a.argv[i], wide - cells(a.argv[i]), "", what);
        }
    }
    return bad;
}
