// killall -- signal every process with a name: psmisc's, by EXACT name.
// pkill is the one that takes a pattern.
#include "base/uargs.h"
#include "base/uask.h"
#include "base/uprocname.h"
#include "rt/sys.h"
#include <errno.h>
#include <ksignal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int o_icase, o_ask, o_quiet, o_verbose;
static const char *o_signal, *o_user;

static const struct uargs_opt OPTS[] = {
    { "signal", 's', "SIGNAL", "send SIGNAL (TERM, KILL, 9...) instead of TERM; also -SIGNAL", 0, &o_signal, 0 },
    { "ignore-case", 'I', 0, "names match in any case", &o_icase, 0, 0 },
    { "interactive", 'i', 0, "ask before each process", &o_ask, 0, 0 },
    { "user", 'u', "USER", "only USER's processes", 0, &o_user, 0 },
    { "quiet", 'q', 0, "say nothing when no process has the name", &o_quiet, 0, 0 },
    { "verbose", 'v', 0, "say which processes were signalled", &o_verbose, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "killall",
    .usage = "[-SIGNAL] [OPTION]... NAME...",
    .summary = "Send a signal to every process called NAME, the whole name.",
    .opts = OPTS,
    .notes = "Exit status: 0 when each NAME had a process and all were signalled, else 1.\n"
             "  killall notepad    killall -9 -v spin_test    pkill takes part of a name.",
};

int main(int argc, char **argv) {
    int sig = uprocname_dash_signal(&argc, argv);
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (o_signal && !(sig = signal_from_name(o_signal))) return uargs_error(&PROG, "not a signal: '%s'", o_signal);
    if (!sig) sig = SIGTERM;
    if (!a.argc) return uargs_error(&PROG, "no process name given");
    struct uprocname_want w = { .icase = o_icase, .by_user = o_user != 0 };
    if (o_user && !uprocname_user(o_user, &w.uid)) return uargs_error(&PROG, "no such user: '%s'", o_user);

    int bad = 0;
    for (int i = 0; i < a.argc; i++) {
        const char *slash = strrchr(a.argv[i], '/');   // /bin/x runs as "x"
        w.name = slash ? slash + 1 : a.argv[i];
        struct proc_info *v;
        int n = uprocname_find(&w, &v);
        if (n < 0) { fprintf(stderr, "killall: out of memory\n"); return 1; }
        if (!n) {
            if (!o_quiet) fprintf(stderr, "killall: %s: no process found\n", a.argv[i]);
            bad = 1;
        }
        for (int k = 0; k < n; k++) {
            if (o_ask) {
                char q[96];
                snprintf(q, sizeof q, "Send SIG%s to %s (%d)?", signal_name(sig), v[k].name, v[k].pid);
                int yes = uask_yes_no(q, 0);
                if (yes == UASK_NO_TERMINAL) { fprintf(stderr, "killall: -i needs a terminal to ask on\n"); return 1; }
                if (!yes) continue;
            }
            if (sys_kill(v[k].pid, sig) != 0) {
                if (sys_errno() == ESRCH) continue;   // gone by itself meanwhile
                fprintf(stderr, "killall: %s (%d): %s\n", v[k].name, v[k].pid, sys_strerror(sys_errno()));
                bad = 1;
            } else if (o_verbose) {
                printf("killed %s (%d) with SIG%s\n", v[k].name, v[k].pid, signal_name(sig));
            }
        }
        free(v);
    }
    return bad;
}
