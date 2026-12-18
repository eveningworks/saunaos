// dirname -- a path without its last component. POSIX's rules: a name
// with no slash is ".", "/" stays "/", and trailing slashes are not a
// component.
#include "base/uargs.h"
#include <stdio.h>
#include <string.h>

static int o_zero;

static const struct uargs_opt OPTS[] = {
    { "zero", 'z', 0, "end each answer with NUL, not newline", &o_zero, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "dirname",
    .usage = "[OPTION] NAME...",
    .summary = "Print each NAME without its last component: the folder it is in.",
    .opts = OPTS,
    .notes = "  dirname /usr/share/doc/top.md   -> /usr/share/doc\n"
             "  dirname top.md                  -> .",
};

static void one(const char *name, char end) {
    size_t n = strlen(name);
    while (n > 1 && name[n - 1] == '/') n--;        // trailing slashes
    while (n > 0 && name[n - 1] != '/') n--;        // the last component
    if (n == 0) { fputs(".", stdout); putchar(end); return; }
    while (n > 1 && name[n - 1] == '/') n--;        // the slashes before it
    fwrite(name, 1, n, stdout);
    putchar(end);
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 1) return uargs_error(&PROG, "missing operand");
    for (int i = 0; i < a.argc; i++) one(a.argv[i], o_zero ? '\0' : '\n');
    return fflush(stdout) ? 1 : 0;
}
