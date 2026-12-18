// `top` -- the process table, live: what `ps` prints once, refreshed in
// place, with a history line per core, the memory in use, and keys to
// sort, find, filter, end a process or change its priority.
//
// procps' `top` and htop are the shape: a summary above a table sorted
// by CPU, a selected row to act on, a refresh on a clock. The look is
// SaunaOS's own -- the Terminal's colours, the selected row in the
// scheme's blue, the keys on a strip along the bottom.
//
// **%CPU IS A SHARE OF ONE CORE**, as procps' (its "Irix mode"): a
// process keeping two cores busy reads 200%. Task Manager divides by the
// machine instead; the header's per-core lines are where the machine's
// share is read here.
//
// THE KEY WAIT IS THE CLOCK: a read with a timeout (tty_termios2's MIN 0,
// TIME N, through uscreen_key()) returns at the next refresh or at a key,
// whichever comes first -- no thread and no polling.
#include "rt/sys.h"
#include "proc_info.h"
#include "query_abi.h"
#include "signal_abi.h"
#include "base/uargs.h"
#include "base/uscreen.h"
#include "base/uusername.h"
#include <keyboard.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/resource.h>

#define HIST 16          // samples in a core's history line
#define FIRST_MS 300     // the first refresh: a rate needs two reads

enum sort { SORT_CPU, SORT_MEM, SORT_TIME, SORT_PID };
enum prompt { P_NONE, P_FIND, P_USER, P_NICE, P_END, P_DELAY };

struct row {
    int pid, ppid, nice, threads;
    unsigned uid, state, wait;
    uint64_t cpu_ns, mem;
    unsigned pm;                 // per mille of ONE core, over the last interval
    char name[PROC_NAME_MAX];
};

struct shown {
    int row;                     // index into g_rows
    char prefix[64];             // the tree's branches, when --tree
};

struct core {
    unsigned index;
    uint64_t busy, now;
    unsigned pm;
    int nhist;
    uint8_t hist[HIST];          // 0..7, oldest first
};

struct was { int pid; uint64_t cpu_ns; };

static struct row *g_rows;
static int g_nrows, g_rowcap;
static struct proc_info *g_info;
static int g_infocap;
static struct was *g_was;
static int g_nwas, g_wascap;
static uint64_t g_was_ns;
static struct shown *g_shown;
static int g_nshown, g_showncap;
static struct core *g_core;
static int g_ncore, g_corecap;
static uint64_t g_mem_total, g_mem_used;
static int g_running;

static int g_sort = SORT_CPU, g_tree, g_ascii;
// The other way round from the column's own order -- which is the most
// first for CPU, memory and time, and the lowest first for PID.
static int g_reverse;
static int g_delay_ms = 1000;
static int g_sel_pid = -1, g_sel = 0, g_scroll = 0;
// Until a key chooses a process, the selection is the TOP row, whatever
// is there -- not whichever process happened to be first in the frame
// before any rate was known.
static int g_chosen;
// The process an End or Priority prompt was opened on, which is the one
// it acts on -- not whatever a refresh has since moved under the
// selection.
static int g_act_pid;
static char g_find[48], g_user[32];
static enum prompt g_prompt;
static char g_pbuf[48];
static int g_plen;
static char g_msg[96];
static uint64_t g_msg_until;

// ---- what is running --------------------------------------------------

#define GROW(p, cap, need) grow((void **)&(p), &(cap), (need), sizeof *(p))
static int grow(void **p, int *cap, int need, size_t size) {
    if (need <= *cap) return 1;
    int n = *cap ? *cap : 64;
    while (n < need) n *= 2;
    void *q = realloc(*p, (size_t)n * size);
    if (!q) return 0;
    *p = q;
    *cap = n;
    return 1;
}

static int by_pid(const void *a, const void *b) {
    return ((const struct row *)a)->pid - ((const struct row *)b)->pid;
}

static int was_by_pid(const void *a, const void *b) {
    return ((const struct was *)a)->pid - ((const struct was *)b)->pid;
}

static struct row *row_of(int pid) {
    struct row key = { .pid = pid };
    return bsearch(&key, g_rows, (size_t)g_nrows, sizeof *g_rows, by_pid);
}

static void read_cores(void) {
    struct query_coreload r;
    int n = 0;
    for (int i = 0; sys_query_record(QUERY_CORELOAD, i, &r, sizeof r) >= (int)sizeof r; i++) {
        if (!GROW(g_core, g_corecap, n + 1)) break;
        struct core *c = &g_core[n];
        if (n >= g_ncore || c->index != r.index) memset(c, 0, sizeof *c);   // new, or renumbered
        else if (r.now_ns > c->now && r.busy_ns >= c->busy) {
            uint64_t pm = (r.busy_ns - c->busy) * 1000ULL / (r.now_ns - c->now);
            c->pm = pm > 1000 ? 1000 : (unsigned)pm;
            if (c->nhist == HIST) memmove(c->hist, c->hist + 1, HIST - 1);
            else c->nhist++;
            c->hist[c->nhist - 1] = (uint8_t)(c->pm * 7 / 1000);
        }
        c->index = (unsigned)r.index;
        c->busy = r.busy_ns;
        c->now = r.now_ns;
        n++;
    }
    g_ncore = n;
}

// One read of the process table: a row per process, its threads' CPU
// time added to it (ps lists threads only with --threads; top never).
static void sample(void) {
    int cap = sys_proc_max();
    if (cap < 1 || !GROW(g_info, g_infocap, cap)) return;
    uint64_t now = sys_monotonic_ns();
    int ninfo = 0;
    for (int i = 0; ninfo < cap && sys_proc_info(i, &g_info[ninfo]) == 0; i++)
        if (g_info[ninfo].pid) ninfo++;   // an empty slot: skip, never stop

    g_nrows = 0;
    g_running = 0;
    for (int i = 0; i < ninfo; i++) {
        const struct proc_info *p = &g_info[i];
        if (p->tgid != p->pid || !GROW(g_rows, g_rowcap, g_nrows + 1)) continue;
        struct row *r = &g_rows[g_nrows++];
        memset(r, 0, sizeof *r);
        r->pid = p->pid;
        r->ppid = p->ppid;
        r->uid = p->uid;
        r->nice = p->nice;
        r->state = p->state;
        r->wait = p->wait_reason;
        r->cpu_ns = p->cpu_ns;
        r->mem = p->mem_bytes;
        r->threads = 1;
        memcpy(r->name, p->name, sizeof r->name);
        r->name[sizeof r->name - 1] = 0;
    }
    qsort(g_rows, (size_t)g_nrows, sizeof *g_rows, by_pid);
    for (int i = 0; i < ninfo; i++) {
        const struct proc_info *p = &g_info[i];
        struct row *r = row_of(p->tgid);
        if (p->state == PROC_STATE_RUNNING) g_running++;
        if (p->tgid == p->pid || !r) continue;
        r->cpu_ns += p->cpu_ns;
        r->threads++;
        if (p->state == PROC_STATE_RUNNING) r->state = PROC_STATE_RUNNING;
    }

    // THE RATE: this read against the last. A process missing from the
    // last one started in between, so all of its time is the interval's.
    uint64_t span = g_was_ns && now > g_was_ns ? now - g_was_ns : 0;
    for (int i = 0; i < g_nrows; i++) {
        struct row *r = &g_rows[i];
        if (!span) { r->pm = 0; continue; }
        struct was key = { .pid = r->pid }, *w = bsearch(&key, g_was, (size_t)g_nwas,
                                                         sizeof *g_was, was_by_pid);
        uint64_t before = w && w->cpu_ns <= r->cpu_ns ? w->cpu_ns : 0;
        uint64_t pm = (r->cpu_ns - before) * 1000ULL / span;
        uint64_t most = 1000ULL * (uint64_t)(g_ncore > 0 ? g_ncore : 1);
        r->pm = (unsigned)(pm > most ? most : pm);
    }
    if (GROW(g_was, g_wascap, g_nrows)) {   // else the next rates read 0
        for (int i = 0; i < g_nrows; i++) g_was[i] = (struct was){ g_rows[i].pid, g_rows[i].cpu_ns };
        g_nwas = g_nrows;   // already in pid order
        g_was_ns = now;
    }

    read_cores();
    struct query_meminfo mi;
    if (sys_query_record(QUERY_MEMINFO, 0, &mi, sizeof mi) >= (int)sizeof mi) {
        g_mem_total = mi.frame_total * mi.frame_bytes;
        uint64_t freeb = mi.frame_free * mi.frame_bytes;
        g_mem_used = g_mem_total > freeb ? g_mem_total - freeb : 0;
    }
}

// ---- what is shown, in what order ----------------------------------------

static int cmp_rows(const struct row *a, const struct row *b) {
    uint64_t x = 0, y = 0;
    switch (g_sort) {
    case SORT_CPU:  x = a->pm; y = b->pm; break;
    case SORT_MEM:  x = a->mem; y = b->mem; break;
    case SORT_TIME: x = a->cpu_ns; y = b->cpu_ns; break;
    default: break;
    }
    int c = x != y ? (x > y ? -1 : 1) : (a->pid > b->pid) - (a->pid < b->pid);
    return g_reverse ? -c : c;
}

// Is the table in descending order now? What the column's marker shows.
static int sort_descending(void) { return (g_sort != SORT_PID) != g_reverse; }

static int cmp_shown(const void *a, const void *b) {
    return cmp_rows(&g_rows[((const struct shown *)a)->row], &g_rows[((const struct shown *)b)->row]);
}

static int contains_ci(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] && (hay[i] | 0x20) == (needle[i] | 0x20)) i++;
        if (i == n) return 1;
    }
    return n == 0;
}

static int wanted(const struct row *r) {
    if (g_find[0] && !contains_ci(r->name, g_find)) return 0;
    if (g_user[0] && strcmp(uusername(r->uid, 0), g_user) != 0) return 0;
    return 1;
}

// `ps --tree`'s branches; --ascii is `pstree -A`'s.
static const char *branch(int last, int guide) {
    if (g_ascii) return guide ? (last ? "   " : "|  ") : (last ? "`- " : "|- ");
    return guide ? (last ? "   " : "│  ") : (last ? "└─ " : "├─ ");
}

// The children of `parent` among the wanted rows, sorted, each followed
// by its own subtree. A row whose parent is not shown is a root.
static void add_tree(const struct shown *cand, int ncand, int parent, const char *prefix, int depth) {
    int first = g_nshown;
    for (int i = 0; i < ncand; i++) {
        const struct row *r = &g_rows[cand[i].row];
        int root = parent == 0 && (r->ppid == 0 || !row_of(r->ppid) || !wanted(row_of(r->ppid)));
        if ((parent && r->ppid == parent && r->pid != parent) || (!parent && root)) {
            if (!GROW(g_shown, g_showncap, g_nshown + 1)) return;
            g_shown[g_nshown++] = cand[i];
        }
    }
    int last = g_nshown;
    qsort(g_shown + first, (size_t)(last - first), sizeof *g_shown, cmp_shown);
    // Copied out: the recursion below grows (and may move) g_shown.
    int nkids = last - first;
    struct shown *kids = nkids ? malloc((size_t)nkids * sizeof *kids) : 0;
    if (nkids && !kids) return;
    memcpy(kids, g_shown + first, (size_t)nkids * sizeof *kids);
    g_nshown = first;
    for (int k = 0; k < nkids; k++) {
        int is_last = k == nkids - 1;
        if (!GROW(g_shown, g_showncap, g_nshown + 1)) break;
        struct shown *s = &g_shown[g_nshown++];
        *s = kids[k];
        if (depth) snprintf(s->prefix, sizeof s->prefix, "%s%s", prefix, branch(is_last, 0));
        else s->prefix[0] = 0;
        char next[64];
        if (depth) snprintf(next, sizeof next, "%s%s", prefix, branch(is_last, 1));
        else next[0] = 0;
        if (depth < 8) add_tree(cand, ncand, g_rows[kids[k].row].pid, next, depth + 1);
    }
    free(kids);
}

static void build_order(void) {
    g_nshown = 0;
    if (!GROW(g_shown, g_showncap, g_nrows > 0 ? g_nrows : 1)) return;
    for (int i = 0; i < g_nrows; i++)
        if (wanted(&g_rows[i])) g_shown[g_nshown++] = (struct shown){ .row = i };
    if (!g_tree) {
        qsort(g_shown, (size_t)g_nshown, sizeof *g_shown, cmp_shown);
        return;
    }
    int ncand = g_nshown;
    struct shown *cand = malloc((size_t)(ncand > 0 ? ncand : 1) * sizeof *cand);
    if (!cand) { qsort(g_shown, (size_t)g_nshown, sizeof *g_shown, cmp_shown); return; }
    memcpy(cand, g_shown, (size_t)ncand * sizeof *cand);
    g_nshown = 0;
    add_tree(cand, ncand, 0, "", 0);
    free(cand);
}

// The selection follows its PROCESS through a re-sort; when that process
// is gone it keeps its place in the list.
static void place_selection(int page) {
    if (g_nshown == 0) { g_sel = 0; g_sel_pid = -1; g_scroll = 0; return; }
    if (!g_chosen) { g_sel = 0; g_sel_pid = -1; }
    for (int i = 0; i < g_nshown; i++)
        if (g_rows[g_shown[i].row].pid == g_sel_pid) { g_sel = i; break; }
    if (g_sel >= g_nshown) g_sel = g_nshown - 1;
    if (g_sel < 0) g_sel = 0;
    g_sel_pid = g_rows[g_shown[g_sel].row].pid;
    if (page < 1) page = 1;
    if (g_sel < g_scroll) g_scroll = g_sel;
    if (g_sel >= g_scroll + page) g_scroll = g_sel - page + 1;
    if (g_scroll > g_nshown - page) g_scroll = g_nshown - page;
    if (g_scroll < 0) g_scroll = 0;
}

// ---- text -------------------------------------------------------------

static const char *state_word(const struct row *r) {
    switch (r->state) {
    case PROC_STATE_RUNNING: return "run";
    case PROC_STATE_READY:   return "ready";
    case PROC_STATE_ZOMBIE:  return "zombie";
    case PROC_STATE_STOPPED: return "stop";
    default: break;
    }
    switch (r->wait) {
    case PROC_WAIT_EVENT: return "event";
    case PROC_WAIT_PIPE:  return "pipe";
    case PROC_WAIT_CHILD: return "child";
    case PROC_WAIT_TIMER: return "timer";
    case PROC_WAIT_KEY:   return "key";
    case PROC_WAIT_TTY:   return "tty";
    case PROC_WAIT_THREAD: return "thread";
    case PROC_WAIT_NET:   return "net";
    case PROC_WAIT_FUTEX: return "futex";
    case PROC_WAIT_SIGNAL: return "signal";
    case PROC_WAIT_LOCK:  return "lock";
    case PROC_WAIT_DISK:  return "disk";
    default: return "wait";
    }
}

static void fmt_time(uint64_t ns, char *out, size_t cap) {
    uint64_t cs = ns / 10000000ULL, s = cs / 100, m = s / 60;
    if (m < 100) snprintf(out, cap, "%llu:%02llu.%02llu", (unsigned long long)m,
                          (unsigned long long)(s % 60), (unsigned long long)(cs % 100));
    else snprintf(out, cap, "%llu:%02llu:%02llu", (unsigned long long)(m / 60),
                  (unsigned long long)(m % 60), (unsigned long long)(s % 60));
}

static void fmt_pct(unsigned pm, char *out, size_t cap) {
    if (pm < 10000) snprintf(out, cap, "%u.%u", pm / 10, pm % 10);
    else snprintf(out, cap, "%u", pm / 10);
}

static void fmt_bytes(uint64_t b, char *out, size_t cap) {
    if (b >= (1ULL << 30)) snprintf(out, cap, "%llu.%llu GiB", (unsigned long long)(b >> 30),
                                    (unsigned long long)((b % (1ULL << 30)) * 10 >> 30));
    else snprintf(out, cap, "%llu MiB", (unsigned long long)(b >> 20));
}

static void fmt_uptime(char *out, size_t cap) {
    uint64_t s = sys_monotonic_ns() / 1000000000ULL;
    if (s < 60) snprintf(out, cap, "%llu s", (unsigned long long)s);
    else if (s < 3600) snprintf(out, cap, "%llu min", (unsigned long long)(s / 60));
    else if (s < 86400) snprintf(out, cap, "%llu:%02llu", (unsigned long long)(s / 3600),
                                 (unsigned long long)(s % 3600 / 60));
    else snprintf(out, cap, "%llu days", (unsigned long long)(s / 86400));
}

static void fmt_delay(int ms, char *out, size_t cap) {
    if (ms % 1000) snprintf(out, cap, "%d.%d s", ms / 1000, ms % 1000 / 100);
    else snprintf(out, cap, "%d s", ms / 1000);
}

static void fmt_clock(char *out, size_t cap) {
    time_t t = time(NULL);
    struct tm tm;
    if (localtime_r(&t, &tm)) snprintf(out, cap, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    else out[0] = 0;
}

// Display columns: every glyph here is one cell wide, so one per
// character -- a UTF-8 continuation byte adds none.
static int width_of(const char *s) {
    int w = 0;
    for (; *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) w++;
    return w;
}

// The bytes of `s` that fit `cols` columns.
static int clip_to(const char *s, int cols) {
    int w = 0, i = 0;
    for (; s[i]; i++) {
        if (((unsigned char)s[i] & 0xC0) != 0x80) {
            if (w == cols) break;
            w++;
        }
    }
    return i;
}

// ---- the row of numbers -----------------------------------------------

static const struct col {
    const char *label;
    int width, left, sort;
} COLS[] = {
    { "PID", 5, 0, SORT_PID }, { "USER", 8, 1, -1 }, { "NI", 3, 0, -1 },
    { "STATE", 6, 1, -1 }, { "%CPU", 5, 0, SORT_CPU }, { "MEM(K)", 8, 0, SORT_MEM },
    { "TIME", 8, 0, SORT_TIME },
};
#define NCOLS ((int)(sizeof COLS / sizeof COLS[0]))

static void row_text(const struct shown *sh, char *out, size_t cap) {
    const struct row *r = &g_rows[sh->row];
    char pct[12], t[16];
    fmt_pct(r->pm, pct, sizeof pct);
    fmt_time(r->cpu_ns, t, sizeof t);
    snprintf(out, cap, "%5d %-8.8s %3d %-6.6s %5s %8llu %8s  %s%s", r->pid,
             uusername(r->uid, 0), r->nice, state_word(r), pct,
             (unsigned long long)(r->mem / 1024), t, sh->prefix, r->name);
}

// ---- the screen ---------------------------------------------------------

#define SGR_RESET  "\x1b[0m"
#define SGR_BOLD   "\x1b[1m"
#define SGR_ACCENT "\x1b[94m"          // the scheme's highlight blue
#define SGR_DIM    "\x1b[90m"
#define SGR_SEL    "\x1b[44;97m"       // the selected row
#define SGR_CAP    "\x1b[100;30m"      // a key's cap on the strip
#define SGR_WARN   "\x1b[93m"

static const char *spark(int level) {
    static const char *const U[8] = { "▁", "▂", "▃", "▄",
                                      "▅", "▆", "▇", "█" };
    static const char *const A[8] = { "_", "_", ".", "-", "-", "=", "#", "#" };
    if (level < 0) level = 0;
    if (level > 7) level = 7;
    return g_ascii ? A[level] : U[level];
}

// One core's cell: "CPU n " + its history + its percentage, 30 columns.
#define CORE_W 32
static void put_core(struct uscreen *s, const struct core *c) {
    uscreen_printf(s, SGR_BOLD "CPU %-2u" SGR_RESET " " SGR_ACCENT, c->index);
    for (int k = 0; k < HIST - c->nhist; k++) uscreen_add(s, " ", 1);
    for (int k = 0; k < c->nhist; k++) uscreen_puts(s, spark(c->hist[k]));
    uscreen_printf(s, SGR_RESET " %4u%%   ", c->pm / 10);
}

static void put_mem(struct uscreen *s, int line) {
    char used[24], total[24];
    fmt_bytes(g_mem_used, used, sizeof used);
    fmt_bytes(g_mem_total, total, sizeof total);
    if (line == 0) {
        int bar = 16, on = g_mem_total ? (int)(g_mem_used * (uint64_t)bar / g_mem_total) : 0;
        if (on < 1 && g_mem_used) on = 1;
        uscreen_puts(s, SGR_BOLD "Memory" SGR_RESET "  " SGR_ACCENT);
        for (int k = 0; k < on; k++) uscreen_puts(s, g_ascii ? "#" : "█");
        uscreen_puts(s, SGR_DIM);
        for (int k = on; k < bar; k++) uscreen_puts(s, g_ascii ? "." : "░");
        uscreen_puts(s, SGR_RESET);
    } else {
        uscreen_printf(s, SGR_DIM "%s of %s" SGR_RESET, used, total);
    }
}

// Padding to column `to`, from `at`.
static void pad(struct uscreen *s, int at, int to) {
    for (; at < to; at++) uscreen_add(s, " ", 1);
}

// The strip's items: a key and what it does.
static const struct { const char *key, *what; } STRIP[] = {
    { "q", "Quit" }, { "P", "CPU" }, { "M", "Memory" }, { "T", "Time" },
    { "k", "End process" }, { "r", "Priority" }, { "t", "Tree" }, { "u", "User" },
    { "/", "Find" }, { "?", "Help" },
};

static void put_strip(struct uscreen *s, int cols) {
    int at = 0;
    if (g_prompt != P_NONE) {
        char line[160];
        const struct row *r = g_act_pid > 0 ? row_of(g_act_pid) : 0;
        const char *name = r ? r->name : "";
        int pid = r ? r->pid : 0;
        switch (g_prompt) {
        case P_FIND:  snprintf(line, sizeof line, "Find: %s", g_pbuf); break;
        case P_USER:  snprintf(line, sizeof line, "Only the processes of user: %s", g_pbuf); break;
        case P_NICE:  snprintf(line, sizeof line, "Nice for %d %s (-20 to 19): %s", pid, name, g_pbuf); break;
        case P_DELAY: snprintf(line, sizeof line, "Refresh every (seconds): %s", g_pbuf); break;
        case P_END:   snprintf(line, sizeof line, "End %d %s?", pid, name); break;
        default: line[0] = 0; break;
        }
        static const char *const END_KEYS[][2] = { { "y", "End" }, { "f", "Force" }, { "Esc", "Cancel" } };
        static const char *const EDIT_KEYS[][2] = { { "Enter", "Apply" }, { "Esc", "Cancel" } };
        const char *const (*keys)[2] = g_prompt == P_END ? END_KEYS : EDIT_KEYS;
        int nkeys = g_prompt == P_END ? 3 : 2;
        // THE KEYS STAY AT THE RIGHT END, whatever is typed: they are
        // measured first and the text is cut short of them. One column
        // is kept free -- the last row's last cell scrolls the console.
        int kw = 0;
        for (int i = 0; i < nkeys; i++)
            kw += (i ? 2 : 0) + width_of(keys[i][0]) + 2 + 1 + width_of(keys[i][1]);
        int room = cols - 1 - kw - 3;
        if (room < 8) { room = cols - 1; nkeys = 0; }   // too narrow: the text alone
        int n = clip_to(line, room);
        uscreen_add(s, line, n);
        at = width_of(line) < room ? width_of(line) : room;
        // The caret is the terminal's own cursor, where the next character goes.
        if (g_prompt != P_END) uscreen_cursor(s, s->rows - 1, at);
        if (nkeys) {
            pad(s, at, cols - 1 - kw);
            for (int i = 0; i < nkeys; i++)
                uscreen_printf(s, "%s" SGR_CAP " %s " SGR_RESET " %s", i ? "  " : "", keys[i][0], keys[i][1]);
        }
        uscreen_eol(s, 1);
        return;
    }
    for (size_t i = 0; i < sizeof STRIP / sizeof STRIP[0]; i++) {
        int w = 3 + 1 + width_of(STRIP[i].what) + 2;
        if (at + w > cols) break;
        uscreen_printf(s, SGR_CAP " %s " SGR_RESET " %s  ", STRIP[i].key, STRIP[i].what);
        at += w;
    }
    uscreen_eol(s, 1);
}

// The rows the table can show under the summary at this size.
static int core_cells_per_line(int cols) {
    int n = (cols - 30) / CORE_W;
    int need = (g_ncore + 1) / 2;    // two lines' worth: memory follows the last used column
    if (n > need) n = need;
    return n < 1 ? 1 : n;
}

static int summary_lines(int rows, int cols) {
    int per = core_cells_per_line(cols);
    int lines = (g_ncore + per - 1) / per;
    if (lines < 2) lines = 2;               // the memory block is two lines
    if (lines > rows / 3) lines = 2;        // too many cores: the machine's line instead
    return lines;
}

static int table_page(int rows, int cols) {
    // header, blank, summary, blank, column titles, rule ... strip
    return rows - (2 + summary_lines(rows, cols) + 3) - 1;
}

static void draw(struct uscreen *s) {
    int rows = s->rows, cols = s->cols;
    uscreen_begin(s);

    // The title line.
    char up[24], delay[16], clock[16], left[160];
    fmt_uptime(up, sizeof up);
    fmt_delay(g_delay_ms, delay, sizeof delay);
    fmt_clock(clock, sizeof clock);
    snprintf(left, sizeof left, " · %d processes · up %s · refresh %s", g_nrows, up, delay);
    uscreen_puts(s, SGR_ACCENT SGR_BOLD "top" SGR_RESET SGR_DIM);
    int at = 3 + width_of(left);
    uscreen_add(s, left, clip_to(left, cols - 3));
    uscreen_puts(s, SGR_RESET);
    char filt[96] = "";
    if (g_find[0] || g_user[0])
        snprintf(filt, sizeof filt, "  %s%s%s%s", g_find[0] ? "find: " : "", g_find,
                 g_find[0] && g_user[0] ? ", " : "", g_user[0] ? "user: " : "");
    if (g_user[0]) strncat(filt, g_user, sizeof filt - strlen(filt) - 1);
    if (filt[0] && at + width_of(filt) + 10 < cols) {
        uscreen_printf(s, SGR_ACCENT "%s" SGR_RESET, filt);
        at += width_of(filt);
    }
    if (g_msg[0] && sys_monotonic_ns() < g_msg_until && at + width_of(g_msg) + 12 < cols) {
        uscreen_printf(s, "  " SGR_WARN "%s" SGR_RESET, g_msg);
        at += 2 + width_of(g_msg);
    }
    if (at + width_of(clock) + 1 < cols) {
        pad(s, at, cols - width_of(clock) - 1);
        uscreen_printf(s, SGR_DIM "%s" SGR_RESET, clock);
    }
    uscreen_eol(s, 0);
    uscreen_eol(s, 0);

    // Cores, then memory at the right of the first two lines.
    int lines = summary_lines(rows, cols), per = core_cells_per_line(cols);
    int machine = (g_ncore + per - 1) / per > lines || g_ncore == 0;
    for (int l = 0; l < lines; l++) {
        int used = 0;
        if (machine) {
            if (l == 0) {
                unsigned sum = 0;
                for (int i = 0; i < g_ncore; i++) sum += g_core[i].pm;
                unsigned avg = g_ncore ? sum / (unsigned)g_ncore : 0;
                char busy[48];
                used = 7 + snprintf(busy, sizeof busy, "%u.%u%% busy on %d cores",
                                    avg / 10, avg % 10, g_ncore);
                uscreen_printf(s, SGR_BOLD "CPU" SGR_RESET "    %s", busy);
            }
        } else {
            for (int k = 0; k < per; k++) {
                int i = l + k * lines;          // down the first column, then the next
                if (i < g_ncore) put_core(s, &g_core[i]);
                else pad(s, 0, CORE_W);
                used += CORE_W;
            }
        }
        if (l < 2) {
            int col = per * CORE_W;
            if (col + 26 > cols) col = cols;    // no room: it goes
            if (col < cols) { pad(s, used, col); put_mem(s, l); }
        }
        uscreen_eol(s, 0);
    }
    uscreen_eol(s, 0);

    // The column titles, in row_text()'s widths. THE SORT MARKER TAKES
    // THE GAP after its (right-aligned) column, so nothing moves.
    for (int i = 0; i < NCOLS; i++) {
        const struct col *c = &COLS[i];
        int padn = c->width - (int)strlen(c->label);
        int sorted = c->sort == g_sort;
        if (!c->left) pad(s, 0, padn);
        uscreen_puts(s, sorted ? SGR_ACCENT SGR_BOLD : SGR_BOLD);
        uscreen_puts(s, c->label);
        uscreen_puts(s, SGR_RESET);
        if (c->left) pad(s, 0, padn);
        if (sorted) uscreen_puts(s, sort_descending() ? SGR_ACCENT "▼" SGR_RESET : SGR_ACCENT "▲" SGR_RESET);
        else uscreen_add(s, " ", 1);
    }
    uscreen_puts(s, " " SGR_BOLD "NAME" SGR_RESET);
    uscreen_eol(s, 0);
    uscreen_puts(s, SGR_DIM);
    for (int k = 0; k < cols; k++) uscreen_puts(s, g_ascii ? "-" : "─");
    uscreen_puts(s, SGR_RESET);
    uscreen_eol(s, 0);

    // The table.
    int page = table_page(rows, cols);
    place_selection(page);
    for (int i = 0; i < page; i++) {
        int idx = g_scroll + i;
        if (idx < g_nshown) {
            char line[256];
            row_text(&g_shown[idx], line, sizeof line);
            const struct row *r = &g_rows[g_shown[idx].row];
            int n = clip_to(line, cols);
            if (idx == g_sel) {
                uscreen_puts(s, SGR_SEL);
                uscreen_add(s, line, n);
                pad(s, width_of(line) < cols ? width_of(line) : cols, cols);
                uscreen_puts(s, SGR_RESET);
            } else {
                int dim = r->name[0] == '[' || r->state == PROC_STATE_ZOMBIE;
                if (dim) uscreen_puts(s, SGR_DIM);
                uscreen_add(s, line, n);
                if (dim) uscreen_puts(s, SGR_RESET);
            }
        } else if (i == 0 && (g_find[0] || g_user[0])) {
            uscreen_puts(s, SGR_DIM "  No process matches -- Esc in / or u clears it." SGR_RESET);
        }
        uscreen_eol(s, 0);
    }
    put_strip(s, cols);
    uscreen_flush(s);
}

static const char HELP[] =
    "top -- the processes, live\n"
    "\n"
    "  Up, Down, PgUp, PgDn,     choose a process\n"
    "  Home, End\n"
    "  P  M  T  N                sort by CPU, memory, CPU time, PID --\n"
    "                            the same key again, or R, reverses it\n"
    "  t                         tree: each process under its parent\n"
    "  /                         find: only processes whose name contains it\n"
    "  u                         only one user's processes (empty: everyone's)\n"
    "  Esc                       clear find and user\n"
    "  k                         end the chosen process -- y asks it (SIGTERM),\n"
    "                            f forces it (SIGKILL)\n"
    "  r                         change its priority (nice, -20 to 19)\n"
    "  d                         change how often the view refreshes\n"
    "  Space                     refresh now\n"
    "  q, Ctrl-C                 quit\n"
    "\n"
    "%CPU is a share of ONE core: two busy cores read 200.\n"
    "MEM(K) is the user memory mapped into the process.\n"
    "\n"
    "Any key returns.";

static void draw_help(struct uscreen *s) {
    uscreen_begin(s);
    int line = 0;
    for (const char *p = HELP; *p && line < s->rows; line++) {
        const char *nl = strchr(p, '\n');
        int n = nl ? (int)(nl - p) : (int)strlen(p);
        char buf[160];
        snprintf(buf, sizeof buf, "%.*s", n, p);
        uscreen_add(s, buf, clip_to(buf, s->cols));
        uscreen_eol(s, line == s->rows - 1);
        p += n + (nl ? 1 : 0);
    }
    uscreen_flush(s);
}

// ---- acting on the selection --------------------------------------------

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_msg, sizeof g_msg, fmt, ap);
    va_end(ap);
    g_msg_until = sys_monotonic_ns() + 4000000000ULL;
}

static void end_selected(int force) {
    const struct row *r = g_act_pid > 0 ? row_of(g_act_pid) : 0;
    if (!r) { say("Process %d has already ended", g_act_pid); return; }
    if (sys_kill(r->pid, force ? SIGKILL : SIGTERM) == 0)
        say("%s %d %s", force ? "Killed" : "Asked to end", r->pid, r->name);
    else
        say("Could not signal %d: %s", r->pid, strerror(sys_errno()));
}

// Seconds with at most one decimal, as "0.5" or "2"; -1 when it is not.
static int parse_delay(const char *v) {
    int ms = 0, frac = -1;
    if (!*v) return -1;
    for (; *v; v++) {
        if (*v == '.' && frac < 0) { frac = 0; continue; }
        if (*v < '0' || *v > '9') return -1;
        if (frac >= 0) {
            if (frac++ == 0) ms += (*v - '0') * 100;
        } else {
            ms = ms * 10 + (*v - '0') * 1000;
            if (ms > 3600000) return -1;
        }
    }
    return ms >= 100 ? ms : -1;
}

static void apply_prompt(void) {
    const struct row *r = g_act_pid > 0 ? row_of(g_act_pid) : 0;
    switch (g_prompt) {
    case P_FIND: snprintf(g_find, sizeof g_find, "%s", g_pbuf); g_chosen = 0; break;
    case P_USER: snprintf(g_user, sizeof g_user, "%s", g_pbuf); g_chosen = 0; break;
    case P_DELAY: {
        int ms = parse_delay(g_pbuf);
        if (ms < 0) say("Not a time: '%s' (0.1 seconds or more)", g_pbuf);
        else g_delay_ms = ms;
        break;
    }
    case P_NICE: {
        char *end;
        long v = strtol(g_pbuf, &end, 10);
        if (!r) { say("Process %d has already ended", g_act_pid); break; }
        if (!g_pbuf[0] || *end || v < -20 || v > 19) { say("Not a nice value: '%s'", g_pbuf); break; }
        if (setpriority(PRIO_PROCESS, r->pid, (int)v) == 0) say("%d %s: nice %ld", r->pid, r->name, v);
        else say("Could not change %d: %s", r->pid, strerror(sys_errno()));
        break;
    }
    default: break;
    }
    g_prompt = P_NONE;
}

// A key while a prompt is open. Returns 1 when the prompt took it.
static int prompt_key(int k) {
    if (g_prompt == P_NONE) return 0;
    if (g_prompt == P_END) {
        if (k == 'y' || k == 'Y') end_selected(0);
        else if (k == 'f' || k == 'F') end_selected(1);
        g_prompt = P_NONE;
        return 1;
    }
    if (k == 27) g_prompt = P_NONE;
    else if (k == '\n' || k == '\r') apply_prompt();
    else if ((k == '\b' || k == 127) && g_plen > 0) {
        while (g_plen > 0 && ((unsigned char)g_pbuf[--g_plen] & 0xC0) == 0x80) {}
        g_pbuf[g_plen] = 0;
    } else if (k >= 32 && k < 127 && g_plen < (int)sizeof g_pbuf - 1) {
        g_pbuf[g_plen++] = (char)k;
        g_pbuf[g_plen] = 0;
    }
    return 1;
}

static void open_prompt(enum prompt p, const char *start) {
    g_prompt = p;
    snprintf(g_pbuf, sizeof g_pbuf, "%s", start ? start : "");
    g_plen = (int)strlen(g_pbuf);
}

// ---- the keys -------------------------------------------------------------

struct keyctx {
    int page;               // table rows on screen, for PgUp/PgDn
    uint64_t *next;         // the next refresh; 0 refreshes now
    int *help;              // the help screen is up
    struct uscreen *scr;
};
enum { K_REDRAW, K_QUIT, K_DRAWN, K_IGNORED };
enum { MOVE_UP, MOVE_DOWN, MOVE_PGUP, MOVE_PGDN, MOVE_HOME, MOVE_END };

static int k_quit(struct keyctx *c, int a) { (void)c; (void)a; return K_QUIT; }
// The sorted column's key again turns the order round, as a click on a
// sorted column header does in Task Manager; R does it for any, as in procps.
static int k_sort(struct keyctx *c, int a) {
    (void)c;
    if (a == g_sort) g_reverse = !g_reverse;
    else { g_sort = a; g_reverse = 0; }
    return K_REDRAW;
}

static int k_reverse(struct keyctx *c, int a) { (void)c; (void)a; g_reverse = !g_reverse; return K_REDRAW; }
static int k_tree(struct keyctx *c, int a) { (void)c; (void)a; g_tree = !g_tree; return K_REDRAW; }
static int k_now(struct keyctx *c, int a) { (void)a; *c->next = 0; return K_REDRAW; }

static int k_clear(struct keyctx *c, int a) {
    (void)c; (void)a;
    g_find[0] = g_user[0] = 0;
    return K_REDRAW;
}

static int k_prompt(struct keyctx *c, int a) {
    (void)c;
    open_prompt((enum prompt)a, a == P_FIND ? g_find : a == P_USER ? g_user : 0);
    return K_REDRAW;
}

// End and Priority act on the process chosen NOW, kept in g_act_pid.
static int k_act(struct keyctx *c, int a) {
    (void)c;
    if (g_sel_pid <= 0) return K_IGNORED;
    g_act_pid = g_sel_pid;
    g_chosen = 1;
    if (a == P_END) g_prompt = P_END;
    else open_prompt((enum prompt)a, 0);
    return K_REDRAW;
}

static int k_help(struct keyctx *c, int a) {
    (void)a;
    *c->help = 1;
    draw_help(c->scr);
    return K_DRAWN;
}

static int k_move(struct keyctx *c, int a) {
    switch (a) {
    case MOVE_UP:   g_sel--; break;
    case MOVE_DOWN: g_sel++; break;
    case MOVE_PGUP: g_sel -= c->page; break;
    case MOVE_PGDN: g_sel += c->page; break;
    case MOVE_HOME: g_sel = 0; break;
    default:        g_sel = g_nshown - 1; break;
    }
    g_sel_pid = -1;
    g_chosen = 1;
    return K_REDRAW;
}

static const struct { int key; int (*act)(struct keyctx *, int); int arg; } KEYS[] = {
    { 'q', k_quit, 0 }, { 'Q', k_quit, 0 },
    { 'P', k_sort, SORT_CPU }, { 'M', k_sort, SORT_MEM }, { 'T', k_sort, SORT_TIME },
    { 'N', k_sort, SORT_PID }, { 'R', k_reverse, 0 }, { 't', k_tree, 0 },
    { '/', k_prompt, P_FIND }, { 'u', k_prompt, P_USER }, { 'd', k_prompt, P_DELAY },
    { 27, k_clear, 0 }, { 'k', k_act, P_END }, { 'r', k_act, P_NICE },
    { ' ', k_now, 0 }, { '?', k_help, 0 },
    { KEY_ARROW_UP, k_move, MOVE_UP }, { KEY_ARROW_DOWN, k_move, MOVE_DOWN },
    { KEY_PAGE_UP, k_move, MOVE_PGUP }, { KEY_PAGE_DOWN, k_move, MOVE_PGDN },
    { KEY_HOME, k_move, MOVE_HOME }, { KEY_END, k_move, MOVE_END },
};

// ---- batch: plain text, for a script or a test -------------------------

static void batch_frame(void) {
    char clock[16], up[24], used[24], total[24];
    fmt_clock(clock, sizeof clock);
    fmt_uptime(up, sizeof up);
    fmt_bytes(g_mem_used, used, sizeof used);
    fmt_bytes(g_mem_total, total, sizeof total);
    printf("top - %s up %s, %d processes, %d running\n", clock, up, g_nrows, g_running);
    unsigned sum = 0;
    for (int i = 0; i < g_ncore; i++) sum += g_core[i].pm;
    unsigned avg = g_ncore ? sum / (unsigned)g_ncore : 0;
    printf("CPU: %u.%u%% busy on %d cores", avg / 10, avg % 10, g_ncore);
    for (int i = 0; i < g_ncore; i++) printf("%s%u: %u%%", i ? ", " : " (", g_core[i].index, g_core[i].pm / 10);
    printf("%s\nMemory: %s of %s\n\n", g_ncore ? ")" : "", used, total);
    printf("%5s %-8s %3s %-6s %5s %8s %8s  %s\n", "PID", "USER", "NI", "STATE", "%CPU", "MEM(K)", "TIME", "NAME");
    for (int i = 0; i < g_nshown; i++) {
        char line[256];
        row_text(&g_shown[i], line, sizeof line);
        printf("%s\n", line);
    }
    fflush(stdout);
}

// ---- main --------------------------------------------------------------

static int o_batch, o_tree, o_ascii;
static const char *o_iter, *o_delay, *o_user, *o_sort;

static const struct uargs_opt OPTS[] = {
    { "batch",  'b', 0, "print plain frames to standard output instead of a screen", &o_batch, 0, 0 },
    { "iterations", 'n', "N", "stop after N frames (batch mode prints one by default)", 0, &o_iter, 0 },
    { "delay",  'd', "SECS", "refresh every SECS seconds, 0.1 or more (default 1)", 0, &o_delay, 0 },
    { "user",   'u', "USER", "show only USER's processes", 0, &o_user, 0 },
    { "sort",   'o', "KEY", "sort by cpu, mem, time or pid (default cpu)", 0, &o_sort, 0 },
    { "tree",   't', 0, "show each process under its parent", &o_tree, 0, 0 },
    { "ascii",  'A', 0, "draw history, bars and the tree in ASCII", &o_ascii, 0, 0 },
    { 0 }
};

static const struct uargs_prog PROG = {
    .name = "top",
    .usage = "[-b] [-n N] [-d SECS] [-u USER] [-o KEY] [--tree] [--ascii]",
    .summary = "The processes, live: CPU, memory and state, refreshed in place.",
    .opts = OPTS,
    .notes = "Keys: q quits, P/M/T/N sort (again, or R, reverses), t tree, / find,\n"
             "u user, k end, r priority, d delay, ? help.\n",
};

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc) return uargs_error(&PROG, "unexpected argument '%s'", a.argv[0]);
    g_tree = o_tree;
    g_ascii = o_ascii;
    long iters = -1;
    if (o_iter) {
        char *end;
        iters = strtol(o_iter, &end, 10);
        if (*end || iters < 1) return uargs_error(&PROG, "-n wants a count of 1 or more, not '%s'", o_iter);
    }
    if (o_delay && (g_delay_ms = parse_delay(o_delay)) < 0)
        return uargs_error(&PROG, "-d wants seconds, 0.1 or more, not '%s'", o_delay);
    if (o_user) snprintf(g_user, sizeof g_user, "%s", o_user);
    if (o_sort) {
        static const char *const KEYS[] = { "cpu", "mem", "time", "pid" };
        int k = -1;
        for (int i = 0; i < 4; i++) if (!strcmp(o_sort, KEYS[i])) k = i;
        if (k < 0) return uargs_error(&PROG, "-o wants cpu, mem, time or pid, not '%s'", o_sort);
        g_sort = k;
    }

    sample();   // the base every rate is measured from

    struct uscreen scr;
    if (o_batch || uscreen_open(&scr) < 0) {
        // BATCH: the same frame as text. One frame by default -- a script
        // asking for one table should not have to know to say so.
        if (iters < 0) iters = 1;
        for (long i = 0; i < iters; i++) {
            sys_sleep_ms(i ? g_delay_ms : FIRST_MS);
            sample();
            build_order();
            if (i) printf("\n");
            batch_frame();
        }
        return 0;
    }

    uint64_t next = sys_monotonic_ns() + (uint64_t)FIRST_MS * 1000000ULL;
    int help = 0;
    long frames = 0;
    build_order();
    draw(&scr);
    for (;;) {
        uint64_t now = sys_monotonic_ns();
        if (now >= next) {
            sample();
            next = now + (uint64_t)g_delay_ms * 1000000ULL;
            if (iters > 0 && ++frames > iters) break;
            build_order();
            if (!help) draw(&scr);
            continue;
        }
        int k = uscreen_key(&scr, (int)((next - now + 999999) / 1000000ULL));
        if (k == USCREEN_TIMEOUT) continue;
        if (k == USCREEN_RESIZE) { uscreen_resized(&scr); help ? draw_help(&scr) : draw(&scr); continue; }
        if (k < 0) break;   // gone, or Ctrl-C
        if (help) { help = 0; draw(&scr); continue; }
        if (prompt_key(k)) { build_order(); draw(&scr); continue; }

        struct keyctx kc = { table_page(scr.rows, scr.cols), &next, &help, &scr };
        int done = K_IGNORED;
        for (size_t i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++)
            if (KEYS[i].key == k) { done = KEYS[i].act(&kc, KEYS[i].arg); break; }
        if (done == K_QUIT) break;
        if (done != K_REDRAW) continue;
        build_order();
        draw(&scr);
    }
    uscreen_close(&scr);
    return 0;
}
