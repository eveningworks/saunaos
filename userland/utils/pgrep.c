// pgrep -- the pids of the processes a pattern matches. What it prints is
// what pkill with the same options signals (base/uprocname.h).
#include "base/uargs.h"
#include "base/uprocname.h"
#include <stdio.h>
#include <stdlib.h>

static int o_exact, o_icase, o_count, o_list;
static const char *o_user, *o_delim;

static const struct uargs_opt OPTS[] = {
    { "exact", 'x', 0, "PATTERN must match the whole name", &o_exact, 0, 0 },
    { "ignore-case", 'i', 0, "match in any case", &o_icase, 0, 0 },
    { "user", 'u', "USER", "only USER's processes", 0, &o_user, 0 },
    { "list-name", 'l', 0, "print each name after its pid", &o_list, 0, 0 },
    { "count", 'c', 0, "print how many there are instead", &o_count, 0, 0 },
    { "delimiter", 'd', "STRING", "put STRING between the pids (default: a newline)", 0, &o_delim, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "pgrep",
    .usage = "[OPTION]... PATTERN\n[OPTION]... -u USER",
    .summary = "Print the pid of every process whose name PATTERN, a regular expression, matches.",
    .opts = OPTS,
    .notes = "Exit status: 0 when a process matched, 1 when none did, 2 for a usage error.\n"
             "  pgrep -l d$    pgrep -x toywm    pgrep -c -u user",
};

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc > 1) return uargs_error(&PROG, "only one pattern can be given");
    if (!a.argc && !o_user) return uargs_error(&PROG, "no pattern given");
    struct uprocname_want w = { .by_user = o_user != 0 };
    if (o_user && !uprocname_user(o_user, &w.uid)) return uargs_error(&PROG, "no such user: '%s'", o_user);
    regex_t re;
    const char *bad = uprocname_regex(&re, a.argc ? a.argv[0] : "", o_exact && a.argc, o_icase);
    if (bad) return uargs_error(&PROG, "%s: '%s'", bad, a.argv[0]);
    w.re = &re;

    struct proc_info *v;
    int n = uprocname_find(&w, &v);
    if (n < 0) { fprintf(stderr, "pgrep: out of memory\n"); return 3; }
    if (o_count) printf("%d\n", n);
    for (int i = 0; i < n && !o_count; i++) {
        printf("%d", v[i].pid);
        if (o_list) printf(" %s", v[i].name);
        fputs(i + 1 < n && o_delim ? o_delim : "\n", stdout);
    }
    free(v);
    return n ? 0 : 1;
}
