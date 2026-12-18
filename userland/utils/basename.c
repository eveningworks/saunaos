// basename -- a path's last component, optionally without a suffix.
// POSIX's rules: trailing slashes go first, "/" stays "/", and a suffix
// equal to the whole name is not removed.
#include "base/uargs.h"
#include <stdio.h>
#include <string.h>

static int o_multiple, o_zero;
static const char *o_suffix;

static const struct uargs_opt OPTS[] = {
    { "multiple", 'a', 0, "take every operand as a NAME", &o_multiple, 0, 0 },
    { "suffix", 's', "SUFFIX", "remove SUFFIX too; implies -a", 0, &o_suffix, 0 },
    { "zero", 'z', 0, "end each answer with NUL, not newline", &o_zero, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "basename",
    .usage = "NAME [SUFFIX]\nOPTION... NAME...",
    .summary = "Print NAME without the folders before it, and without SUFFIX if it ends with it.",
    .opts = OPTS,
    .notes = "  basename /usr/share/doc/top.md .md   -> top\n"
             "  basename -s .c a.c b.c               -> a, b",
};

static void one(const char *name, const char *suffix, char end) {
    size_t n = strlen(name);
    while (n > 1 && name[n - 1] == '/') n--;
    size_t s = n;
    while (s > 0 && name[s - 1] != '/') s--;
    if (n == 1 && name[0] == '/') s = 0;   // "/" and "///" are "/"
    size_t len = n - s;
    size_t sl = suffix ? strlen(suffix) : 0;
    if (sl && sl < len && !memcmp(name + n - sl, suffix, sl)) len -= sl;
    fwrite(name + s, 1, len, stdout);
    putchar(end);
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 1) return uargs_error(&PROG, "missing operand");
    char end = o_zero ? '\0' : '\n';
    if (o_multiple || o_suffix) {
        for (int i = 0; i < a.argc; i++) one(a.argv[i], o_suffix, end);
    } else {
        if (a.argc > 2) return uargs_error(&PROG, "extra operand '%s'", a.argv[2]);
        one(a.argv[0], a.argc == 2 ? a.argv[1] : 0, end);
    }
    return fflush(stdout) ? 1 : 0;
}
