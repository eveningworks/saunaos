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

static const char *g_classes, *g_proc, *g_count, *g_secs, *g_size, *g_outpath;
static int g_failed, g_summary, g_tsv, g_bypath;

static const struct uargs_opt OPTS[] = {
    { "class",   'c', "LIST",  "only these classes: file,process,settings,network,ipc", 0, &g_classes },
    { "process", 'p', "WHO",   "only the process with this pid or name", 0, &g_proc },
    { "failed",  'f', 0,       "only calls that failed", &g_failed, 0 },
    { "count",   'n', "N",     "stop after N events", 0, &g_count },
    { "time",    't', "SECS",  "stop after SECS seconds", 0, &g_secs },
    { "size",    's', "KIB",   "the ring's size in KiB (default 1024)", 0, &g_size },
    { "summary", 'S', 0,       "count instead of listing: one row per process and operation", &g_summary, 0 },
    { "by-path", 0,   0,       "with --summary, a row per path as well", &g_bypath, 0 },
    { "tsv",     0,   0,       "tab-separated output, for a program to read", &g_tsv, 0 },
    { "output",  'o', "FILE",  "write to FILE instead of stdout", 0, &g_outpath },
    { 0 },
};

static const struct uargs_prog PROG = {
    .name = "pmon",
    .usage = "[-f] [-S [--by-path]] [--tsv] [-o FILE] [-c LIST] [-p WHO] [-n N] [-t SECS] [-s KIB]",
    .summary = "Print what every process asks the system -- files, processes, settings,\n"
               "the network and IPC -- one line per call, with its path, its result and\n"
               "how long it took, until Ctrl-C.",
    .opts = OPTS,
    .notes = "One monitor runs at a time (Process Monitor is one), and it is an\n"
             "administrator's: run it as root or through sudo. pmon's own calls are\n"
             "never shown. A ring that fills drops events and says how many.\n"
             "--summary counts until Ctrl-C, -t or SIGTERM and prints the table then,\n"
             "most calls first (Procmon's Count Occurrences). With -o FILE, the file's\n"
             "first line is `#pmon armed` once the ring is running.",
};

static volatile int g_stop;
static FILE *g_out;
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

// A --tsv field: a tab, a newline or a backslash in a path would move the
// columns, so each is written as \t, \n, \\ (pmon_capture.py undoes it).
static const char *tsv(const char *in, char *out, size_t cap) {
    size_t o = 0;
    for (; *in && o + 3 < cap; in++) {
        char e = *in == '\t' ? 't' : *in == '\n' ? 'n' : *in == '\\' ? '\\' : 0;
        if (e) { out[o++] = '\\'; out[o++] = e; }
        else out[o++] = *in;
    }
    out[o] = '\0';
    return out;
}

static void print(const struct pmon_rec *r, uint64_t start_ns) {
    char op[40], path[2 * PMON_STR_MAX + 16], res[40], det[80], who[PROC_NAME_MAX + 16];
    uint64_t t = r->time_ns > start_ns ? r->time_ns - start_ns : 0;
    snprintf(who, sizeof who, "%s(%d)", name_of(r->tgid), r->tgid);
    upmon_op_name(r, op, sizeof op);
    upmon_path(r, path, sizeof path);
    upmon_result(r, res, sizeof res);
    upmon_detail(r, det, sizeof det);
    if (g_tsv) {
        static char epath[4 * PMON_STR_MAX + 32], edet[200];
        fprintf(g_out, "event\t%lu\t%s\t%d\t%d\t%s\t%s\t%s\t%s\t%lu\t%s\n", (unsigned long)(t / 1000ull),
                name_of(r->tgid), r->tgid, r->tid, upmon_class_name(r->cls), op,
                tsv(path, epath, sizeof epath), res, (unsigned long)(r->dur_ns / 1000ull),
                tsv(det, edet, sizeof edet));
        return;
    }
    fprintf(g_out, "%5lu.%06lu  %-18s %-14s %s  %s", (unsigned long)(t / 1000000000ull),
            (unsigned long)(t / 1000ull % 1000000ull), who, op, path, res);
    if (r->dur_ns) fprintf(g_out, "  %lu.%02lu ms", (unsigned long)(r->dur_ns / 1000000ull),
                           (unsigned long)(r->dur_ns / 10000ull % 100ull));
    if (det[0]) fprintf(g_out, "  %s", det);
    fprintf(g_out, "\n");
}

// ---- --summary: a row per process and operation (and path) ----------------
//
// An open-addressed table that doubles: a capture of a busy desktop with
// --by-path is thousands of rows, and a list searched per event would be
// the slowest part of the program.
struct row {
    int tgid;
    uint8_t cls;
    char *op, *path;       // owned
    uint64_t count, failed, total_ns, max_ns;
};
static struct row *g_rows;
static size_t g_nrows, g_caprows;
static uint64_t g_lost;   // events not counted for want of memory: reported as dropped

static uint64_t row_hash(int tgid, const char *op, const char *path) {
    uint64_t h = 1469598103934665603ull ^ (uint64_t)(uint32_t)tgid;
    for (const char *p = op; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull;
    h = (h ^ 0xFF) * 1099511628211ull;
    for (const char *p = path; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull;
    return h;
}

static int rows_grow(void) {
    size_t cap = g_caprows ? g_caprows * 2 : 256;
    struct row *n = calloc(cap, sizeof *n);
    if (!n) return 0;
    for (size_t i = 0; i < g_caprows; i++) {
        if (!g_rows[i].op) continue;
        size_t j = row_hash(g_rows[i].tgid, g_rows[i].op, g_rows[i].path) & (cap - 1);
        while (n[j].op) j = (j + 1) & (cap - 1);
        n[j] = g_rows[i];
    }
    free(g_rows);
    g_rows = n;
    g_caprows = cap;
    return 1;
}

static void count(const struct pmon_rec *r) {
    char op[40], path[2 * PMON_STR_MAX + 16];
    upmon_op_name(r, op, sizeof op);
    if (g_bypath) upmon_path(r, path, sizeof path);
    else path[0] = '\0';
    if ((g_nrows + 1) * 2 > g_caprows && !rows_grow()) { g_lost++; return; }
    size_t j = row_hash(r->tgid, op, path) & (g_caprows - 1);
    while (g_rows[j].op && (g_rows[j].tgid != r->tgid || strcmp(g_rows[j].op, op) || strcmp(g_rows[j].path, path)))
        j = (j + 1) & (g_caprows - 1);
    struct row *w = &g_rows[j];
    if (!w->op) {
        w->op = strdup(op);
        w->path = strdup(path);
        if (!w->op || !w->path) { free(w->op); free(w->path); w->op = 0; g_lost++; return; }
        w->tgid = r->tgid;
        name_of(r->tgid);   // named now, while it may still be running
        w->cls = r->cls;
        g_nrows++;
    }
    w->count++;
    if (upmon_failed(r)) w->failed++;
    w->total_ns += r->dur_ns;
    if (r->dur_ns > w->max_ns) w->max_ns = r->dur_ns;
}

static int by_count(const void *a, const void *b) {
    const struct row *x = a, *y = b;
    if (!x->op || !y->op) return !x->op - !y->op;   // empty slots last
    return x->count < y->count ? 1 : x->count > y->count ? -1 : 0;
}

static void print_summary(uint64_t events, uint64_t dropped, double secs) {
    if (g_rows) qsort(g_rows, g_caprows, sizeof *g_rows, by_count);
    if (!g_tsv) fprintf(g_out, "%7s %6s %10s %9s  %-18s %-9s %-14s %s\n", "calls", "failed", "total ms",
                        "max ms", "process(pid)", "class", "operation", "path");
    for (size_t i = 0; i < g_nrows; i++) {
        const struct row *w = &g_rows[i];
        char who[PROC_NAME_MAX + 16];
        snprintf(who, sizeof who, "%s(%d)", name_of(w->tgid), w->tgid);
        static char epath[4 * PMON_STR_MAX + 32];
        if (g_tsv)
            fprintf(g_out, "row\t%lu\t%lu\t%lu\t%lu\t%s\t%d\t%s\t%s\t%s\n", (unsigned long)w->count,
                    (unsigned long)w->failed, (unsigned long)(w->total_ns / 1000ull),
                    (unsigned long)(w->max_ns / 1000ull), name_of(w->tgid), w->tgid,
                    upmon_class_name(w->cls), w->op, tsv(w->path, epath, sizeof epath));
        else
            fprintf(g_out, "%7lu %6lu %10.2f %9.2f  %-18s %-9s %-14s %s\n", (unsigned long)w->count,
                    (unsigned long)w->failed, (double)w->total_ns / 1e6, (double)w->max_ns / 1e6, who,
                    upmon_class_name(w->cls), w->op, w->path);
    }
    // LAST, so a reader polling for this line has the rows already.
    if (g_tsv) fprintf(g_out, "pmon\t%lu\t%lu\t%.2f\n", (unsigned long)events, (unsigned long)dropped, secs);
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

    g_out = stdout;
    if (g_outpath && !(g_out = fopen(g_outpath, "w"))) {
        fprintf(stderr, "pmon: %s: %s\n", g_outpath, strerror(errno));
        return 1;
    }
    // BEFORE the ring starts: a capturer may send SIGTERM the moment it
    // reads `#pmon armed`, and the default action would lose the summary.
    signal(SIGINT, on_int);
    signal(SIGTERM, on_int);
    struct upmon m;
    if (upmon_start(&m, (size_t)kib, classes) < 0) {
        fprintf(stderr, "pmon: %s\n", errno == EBUSY ? "another monitor is running"
                                     : errno == EPERM ? "an administrator's: run it as root"
                                     : strerror(errno));
        return 1;
    }
    if (g_outpath) {   // a capturing program waits for this before it acts
        fprintf(g_out, "#pmon armed\t%d\n", sys_getpid());
        fflush(g_out);
    }
    static volatile uint32_t word;
    sys_wakeword(&word);
    uint64_t t0 = sys_monotonic_ns();
    uint64_t start = m.h->start_ns, until = secs ? t0 + (uint64_t)secs * 1000000000ull : 0;
    long shown = 0;
    int limited = 0;
    while (!g_stop) {
        uint32_t seen = word;
        const struct pmon_rec *r;
        while ((r = upmon_next(&m)) != 0) {
            learn_spawn(r);
            if (!wanted(r)) continue;
            if (g_summary) count(r);
            else print(r, start);
            if (limit && ++shown >= limit) { g_stop = limited = 1; break; }
        }
        fflush(g_out);
        if (until && sys_monotonic_ns() >= until) break;
        if (!g_stop) sys_futex_wait(&word, seen, 200);
    }
    // What is left in the ring when Ctrl-C, -t or SIGTERM came is counted
    // too -- not past -n, which is a limit.
    for (const struct pmon_rec *r; !limited && (r = upmon_next(&m)) != 0;) {
        learn_spawn(r);
        if (wanted(r) && g_summary) count(r);
    }
    uint64_t dropped = upmon_dropped(&m), events = m.h->events;
    upmon_stop(&m);
    if (g_summary) print_summary(events, dropped + g_lost, (double)(sys_monotonic_ns() - t0) / 1e9);
    if (g_out != stdout) fclose(g_out);
    else fflush(stdout);
    fprintf(stderr, "pmon: %lu events, %lu dropped\n", (unsigned long)events, (unsigned long)dropped);
    return 0;
}
