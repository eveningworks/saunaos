// pkill -- signal every process whose name a pattern matches: pgrep's
// selection (base/uprocname.h), so `pgrep -l` with the same options shows
// what this would hit.
//
// IT REFUSES A PATTERN-LESS CALL WITHOUT -u, as pgrep does: an empty
// pattern matches everything.
#include "base/uargs.h"
#include "base/uprocname.h"
#include "rt/sys.h"
#include <errno.h>
#include <ksignal.h>
#include <stdio.h>
#include <stdlib.h>

static int o_exact, o_icase, o_count, o_echo;
static const char *o_user, *o_signal;

static const struct uargs_opt OPTS[] = {
    { "signal", 0, "SIGNAL", "send SIGNAL (TERM, KILL, 9...) instead of TERM; also -SIGNAL", 0, &o_signal, 0 },
    { "exact", 'x', 0, "PATTERN must match the whole name", &o_exact, 0, 0 },
    { "ignore-case", 'i', 0, "match in any case", &o_icase, 0, 0 },
    { "user", 'u', "USER", "only USER's processes", 0, &o_user, 0 },
    { "echo", 'e', 0, "say which processes were signalled", &o_echo, 0, 0 },
    { "count", 'c', 0, "print how many matched", &o_count, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "pkill",
    .usage = "[-SIGNAL] [OPTION]... PATTERN\n[-SIGNAL] [OPTION]... -u USER",
    .summary = "Send a signal to every process whose name PATTERN, a regular expression, matches.",
    .opts = OPTS,
    .notes = "`pgrep -l PATTERN` shows what it would hit. killall takes a whole name.\n"
             "Exit status: 0 when a process was signalled, 1 when none was, 2 for a usage error.\n"
             "  pkill -e note    pkill -9 -x spin_test",
};

int main(int argc, char **argv) {
    int sig = uprocname_dash_signal(&argc, argv);
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (o_signal && !(sig = signal_from_name(o_signal))) return uargs_error(&PROG, "not a signal: '%s'", o_signal);
    if (!sig) sig = SIGTERM;
    if (a.argc > 1) return uargs_error(&PROG, "only one pattern can be given");
    if (!a.argc && !o_user) return uargs_error(&PROG, "no pattern given");
    struct uprocname_want w = { .by_user = o_user != 0 };
    if (o_user && !uprocname_user(o_user, &w.uid)) return uargs_error(&PROG, "no such user: '%s'", o_user);
    regex_t re;
    const char *bad = uprocname_regex(&re, a.argc ? a.argv[0] : "", o_exact && a.argc, o_icase);
    if (bad) return uargs_error(&PROG, "%s: '%s'", bad, a.argv[0]);
    w.re = &re;

    struct proc_info *v;
    int n = uprocname_find(&w, &v), hit = 0;
    if (n < 0) { fprintf(stderr, "pkill: out of memory\n"); return 3; }
    for (int i = 0; i < n; i++) {
        if (sys_kill(v[i].pid, sig) == 0) {
            hit++;
            if (o_echo) printf("%s killed (pid %d)\n", v[i].name, v[i].pid);
        } else if (sys_errno() != ESRCH) {   // gone by itself meanwhile
            fprintf(stderr, "pkill: killing pid %d (%s) failed: %s\n", v[i].pid, v[i].name,
                    sys_strerror(sys_errno()));
        }
    }
    if (o_count) printf("%d\n", n);
    free(v);
    return hit ? 0 : 1;
}
