#include "base/uprocname.h"
#include "rt/sys.h"
#include <ksignal.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <knum.h>

static int named(const struct uprocname_want *w, const char *have) {
    if (w->re) return regexec(w->re, have, 0, 0, 0) == 0;
    size_t n = PROC_NAME_MAX - 1;
    return (w->icase ? strncasecmp(w->name, have, n) : strncmp(w->name, have, n)) == 0;
}

static int by_pid(const void *a, const void *b) {
    const struct proc_info *x = a, *y = b;
    return x->pid < y->pid ? -1 : x->pid > y->pid;
}

int uprocname_find(const struct uprocname_want *w, struct proc_info **out) {
    struct proc_info *v = 0, p;
    int n = 0, cap = 0, me = getpid();
    *out = 0;
    for (int i = 0; sys_proc_info(i, &p) == 0; i++) {
        if (!p.pid || p.pid != p.tgid || p.pid == me || p.state == PROC_STATE_ZOMBIE || p.name[0] == '[') continue;
        if (w->by_user && p.euid != w->uid) continue;
        if (!named(w, p.name)) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 16;
            struct proc_info *more = realloc(v, (size_t)cap * sizeof *v);
            if (!more) { free(v); return -1; }
            v = more;
        }
        v[n++] = p;
    }
    if (n) qsort(v, (size_t)n, sizeof *v, by_pid);
    *out = v;
    return n;
}

const char *uprocname_regex(regex_t *re, const char *pattern, int whole, int icase) {
    size_t n = strlen(pattern) + 5;
    char *p = malloc(n);
    if (!p) return "out of memory";
    snprintf(p, n, whole ? "^(%s)$" : "%s", pattern);
    int rc = regcomp(re, p, REG_EXTENDED | REG_NOSUB | (icase ? REG_ICASE : 0));
    free(p);
    return rc ? "not a regular expression" : 0;
}

int uprocname_user(const char *who, uint32_t *uid) {
    struct passwd *pw = getpwnam(who);
    if (pw) { *uid = pw->pw_uid; return 1; }
    return k_parse_u32(who, uid);
}

int uprocname_dash_signal(int *argc, char **argv) {
    for (int i = 1; i < *argc && strcmp(argv[i], "--"); i++) {
        if (argv[i][0] != '-' || !argv[i][1] || argv[i][1] == '-') continue;
        // One letter is an option; no signal is named by one.
        int sig = argv[i][2] || (argv[i][1] >= '0' && argv[i][1] <= '9') ? signal_from_name(argv[i] + 1) : 0;
        if (!sig) continue;
        for (int j = i; j < *argc; j++) argv[j] = argv[j + 1];
        (*argc)--;
        return sig;
    }
    return 0;
}
