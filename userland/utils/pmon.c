// pmon -- the monitor ring as text: every process's file, process,
// settings, network and IPC calls, one line each, as they happen.
// Process Monitor's source on a console, and the lever its tests pull
// (docs/design/procmon-design.md). The kernel records; base/upmon.h names.
#include "rt/sys.h"
#include "syscall_abi.h"
#include "proc_info.h"
#include "base/uargs.h"
#include "base/upmon.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *g_classes, *g_proc, *g_count, *g_secs, *g_size;
static int g_failed;

static const struct uargs_opt OPTS[] = {
    { "class",   'c', "LIST",  "only these classes: file,process,settings,network,ipc", 0, &g_classes },
    { "process", 'p', "WHO",   "only the process with this pid or name", 0, &g_proc },
    { "failed",  'f', 0,       "only calls that failed", &g_failed, 0 },
    { "count",   'n', "N",     "stop after N events", 0, &g_count },
    { "time",    't', "SECS",  "stop after SECS seconds", 0, &g_secs },
    { "size",    's', "KIB",   "the ring's size in KiB (default 1024)", 0, &g_size },
    { 0 },
};

static const struct uargs_prog PROG = {
    .name = "pmon",
    .usage = "[-f] [-c LIST] [-p WHO] [-n N] [-t SECS] [-s KIB]",
    .summary = "Print what every process asks the system -- files, processes, settings,\n"
               "the network and IPC -- one line per call, with its path, its result and\n"
               "how long it took, until Ctrl-C.",
    .opts = OPTS,
    .notes = "One monitor runs at a time (Process Monitor is one), and it is an\n"
             "administrator's: run it as root or through sudo. pmon's own calls are\n"
             "never shown. A ring that fills drops events and says how many.",
};

static volatile int g_stop;
static void on_int(int sig) { (void)sig; g_stop = 1; }

// pid -> name, from proc_info, kept so a process that exits still has one.
struct pname { int pid; char name[PROC_NAME_MAX]; };
static struct pname *g_names;
static size_t g_nnames, g_capnames;

static struct pname *name_slot(int pid) {
    for (size_t i = 0; i < g_nnames; i++) if (g_names[i].pid == pid) return &g_names[i];
    if (g_nnames == g_capnames) {
        size_t cap = g_capnames ? g_capnames * 2 : 64;
        struct pname *n = realloc(g_names, cap * sizeof *n);
        if (!n) return 0;
        g_names = n;
        g_capnames = cap;
    }
    struct pname *s = &g_names[g_nnames++];
    s->pid = pid;
    s->name[0] = '\0';
    return s;
}

static const char *name_of(int pid) {
    struct pname *s = name_slot(pid);
    if (!s) return "?";
    if (!s->name[0]) {
        struct proc_info p;
        for (int i = 0; sys_proc_info(i, &p) == 0; i++)
            if (p.pid == pid) { snprintf(s->name, sizeof s->name, "%s", p.name); break; }
        if (!s->name[0]) snprintf(s->name, sizeof s->name, "?");
    }
    return s->name;
}

// A spawn names its child before the child's first call: the program's file name.
static void learn_spawn(const struct pmon_rec *r) {
    if (r->op != SYS_SPAWN || upmon_failed(r) || !r->d[0]) return;
    size_t n;
    const char *s = upmon_str(r, 0, &n);
    const char *base = s;
    for (size_t i = 0; i < n; i++) if (s[i] == '/') base = s + i + 1;
    struct pname *slot = name_slot((int)r->d[0]);
    if (slot) snprintf(slot->name, sizeof slot->name, "%.*s", (int)(s + n - base), base);
}

static int wanted(const struct pmon_rec *r) {
    if (g_failed && !upmon_failed(r)) return 0;
    if (!g_proc) return 1;
    char *end;
    long pid = strtol(g_proc, &end, 10);
    if (!*end) return r->tgid == pid;
    return !strcmp(name_of(r->tgid), g_proc);
}

static void print(const struct pmon_rec *r, uint64_t start_ns) {
    char op[40], path[2 * PMON_STR_MAX + 16], res[40], det[80], who[PROC_NAME_MAX + 16];
    uint64_t t = r->time_ns > start_ns ? r->time_ns - start_ns : 0;
    snprintf(who, sizeof who, "%s(%d)", name_of(r->tgid), r->tgid);
    printf("%5lu.%06lu  %-18s %-14s %s  %s", (unsigned long)(t / 1000000000ull),
           (unsigned long)(t / 1000ull % 1000000ull), who, upmon_op_name(r, op, sizeof op),
           upmon_path(r, path, sizeof path), upmon_result(r, res, sizeof res));
    if (r->dur_ns) printf("  %lu.%02lu ms", (unsigned long)(r->dur_ns / 1000000ull),
                          (unsigned long)(r->dur_ns / 10000ull % 100ull));
    upmon_detail(r, det, sizeof det);
    if (det[0]) printf("  %s", det);
    printf("\n");
}

static unsigned parse_classes(const char *list) {
    unsigned mask = 0;
    char *buf = strdup(list);
    if (!buf) return 0;
    for (char *s = strtok(buf, ","); s; s = strtok(0, ",")) {
        int c = upmon_class_lookup(s);
        if (!c) { uargs_error(&PROG, "no class named '%s'", s); mask = 0; break; }
        mask |= 1u << c;
    }
    free(buf);
    return mask;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc) return uargs_error(&PROG, "no operands");
    unsigned classes = PMON_CLASS_ALL;
    if (g_classes && !(classes = parse_classes(g_classes))) return UARGS_USAGE;
    long limit = g_count ? strtol(g_count, 0, 10) : 0;
    long secs = g_secs ? strtol(g_secs, 0, 10) : 0;
    long kib = g_size ? strtol(g_size, 0, 10) : 1024;
    if (limit < 0 || secs < 0 || kib <= 0) return uargs_error(&PROG, "a positive number");

    struct upmon m;
    if (upmon_start(&m, (size_t)kib, classes) < 0) {
        fprintf(stderr, "pmon: %s\n", errno == EBUSY ? "another monitor is running"
                                     : errno == EPERM ? "an administrator's: run it as root"
                                     : strerror(errno));
        return 1;
    }
    signal(SIGINT, on_int);
    signal(SIGTERM, on_int);
    static volatile uint32_t word;
    sys_wakeword(&word);
    uint64_t start = m.h->start_ns, until = secs ? sys_monotonic_ns() + (uint64_t)secs * 1000000000ull : 0;
    long shown = 0;
    while (!g_stop) {
        uint32_t seen = word;
        const struct pmon_rec *r;
        while ((r = upmon_next(&m)) != 0) {
            learn_spawn(r);
            if (!wanted(r)) continue;
            print(r, start);
            if (limit && ++shown >= limit) { g_stop = 1; break; }
        }
        fflush(stdout);
        if (until && sys_monotonic_ns() >= until) break;
        if (!g_stop) sys_futex_wait(&word, seen, 200);
    }
    uint64_t dropped = upmon_dropped(&m), events = m.h->events;
    upmon_stop(&m);
    fprintf(stderr, "pmon: %lu events, %lu dropped\n", (unsigned long)events, (unsigned long)dropped);
    return 0;
}
