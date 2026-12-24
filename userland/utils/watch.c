// watch -- run a command again and again and keep its output on the
// screen: procps' watch, on base/uscreen.h.
//
// The command runs through `tosh -c`, so a pipe or a glob in quotes works.
// Its output is a pipe, not the terminal: a program that colours or pages
// for a person does neither, and an escape sequence in what it prints is
// left out.
#include "base/uargs.h"
#include "base/uscreen.h"
#include "base/uutf8.h"
#include "base/uwcwidth.h"
#include "base/udate.h"
#include "keyboard.h"
#include "rt/sys.h"
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int o_diff, o_notitle, o_errexit, o_chgexit;
static const char *o_every;

static const struct uargs_opt OPTS[] = {
    { "interval", 'n', "SECONDS", "wait SECONDS between runs (default 2; at least 0.1)", 0, &o_every, 0 },
    { "differences", 'd', 0, "mark what changed since the last run", &o_diff, 0, 0 },
    { "no-title", 't', 0, "leave out the two lines at the top", &o_notitle, 0, 0 },
    { "errexit", 'e', 0, "stop when COMMAND fails, and exit as it did", &o_errexit, 0, 0 },
    { "chgexit", 'g', 0, "stop when the output changes", &o_chgexit, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "watch",
    .usage = "[OPTION]... COMMAND [ARGUMENT]...",
    .summary = "Run COMMAND every two seconds and show what it prints, a screen of it. q ends it.",
    .opts = OPTS,
    .notes = "COMMAND goes to the shell: quote a line with a pipe in it.\n"
             "  watch df    watch -n 0.5 -d 'ps | head'    watch -g ls /media",
    .first_operand_ends_options = 1,
};

// The output, whole up to OUT_MAX: -g compares it, the screen shows its start.
#define OUT_MAX (1024 * 1024)
struct out { char *b; size_t n, cap; int status; };

static int grow(struct out *o, size_t need) {
    if (need <= o->cap) return 1;
    size_t cap = o->cap ? o->cap * 2 : 16384;
    char *b = realloc(o->b, cap);
    if (!b) return 0;
    o->b = b;
    o->cap = cap;
    return 1;
}

// End the shell AND WHAT IT RUNS: tosh gives each job a process group of its
// own, so neither a signal to the shell nor the terminal's Ctrl-C reaches
// it. The tree is read first: a child of an ended shell is init's.
static void end_tree(int root) {
    struct { int pid, ppid; } *v = 0;
    int n = 0, cap = 0;
    struct proc_info p;
    for (int i = 0; sys_proc_info(i, &p) == 0; i++) {
        if (!p.pid || p.pid != p.tgid) continue;
        if (n == cap) {
            void *more = realloc(v, (size_t)(cap = cap ? cap * 2 : 64) * sizeof *v);
            if (!more) break;
            v = more;
        }
        v[n].pid = p.pid;
        v[n++].ppid = p.ppid;
    }
    // v[0..found) are the tree's, each child moved up behind its parent.
    int found = 0;
    for (int i = 0; i < n && !found; i++)
        if (v[i].pid == root) { v[i] = v[0]; v[0].pid = root; found = 1; }
    for (int at = 0; at < found; at++)
        for (int i = found; i < n; i++)
            if (v[i].ppid == v[at].pid) {
                int pid = v[i].pid, ppid = v[i].ppid;
                v[i] = v[found];
                v[found].pid = pid;
                v[found++].ppid = ppid;
            }
    for (int i = 0; i < found; i++) sys_kill(v[i].pid, SIGTERM);
    if (!found) sys_kill(root, SIGTERM);
    free(v);
}

// 1; 0 when the person asked to stop meanwhile (a signal ends the read).
static int run(char *line, struct out *o) {
    int p[2];
    o->n = 0;
    o->status = 127;
    if (pipe(p) != 0) return 1;
    char *const argv[] = { "tosh", "-c", line, 0 };
    struct sys_spawn_opts s;
    sys_spawn_opts_init(&s);
    int null = open("/dev/null", O_RDONLY);
    s.argv = argv;
    s.env = environ;
    s.stdin_fd = null;       // the keys are watch's
    s.stdout_fd = p[1];
    s.stderr_fd = p[1];
    s.pgid = PGID_NEW;       // Ctrl-C is watch's: a shell it ended first leaves its command to init
    int pid = sys_spawn_opts("/bin/tosh", &s);
    int e = errno;
    close(p[1]);
    if (null >= 0) close(null);
    if (pid < 0) {
        close(p[0]);
        if (grow(o, 128)) o->n = (size_t)snprintf(o->b, o->cap, "watch: /bin/tosh: %s", strerror(e));
        return 1;
    }
    int go_on = 1;
    static char buf[4096];
    for (;;) {
        ssize_t r = read(p[0], buf, sizeof buf);
        if (r < 0 && errno == EINTR) {
            if (uscreen_quitting()) { go_on = 0; end_tree(pid); break; }
            continue;
        }
        if (r <= 0) break;
        if (o->n < OUT_MAX && grow(o, o->n + (size_t)r)) { memcpy(o->b + o->n, buf, (size_t)r); o->n += (size_t)r; }
    }
    close(p[0]);
    int st;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    o->status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
    return go_on;
}

// A screenful as cells, so two runs compare by what is SEEN. 0 is empty; a
// wide character's second cell is CONT.
#define CONT 0xFFFFFFFFu
static uint32_t *g_now, *g_was;
static int g_rows, g_cols, g_had;

static void lay_out(const struct out *o) {
    memset(g_now, 0, (size_t)(g_rows * g_cols) * sizeof *g_now);
    int row = 0, col = 0;
    for (size_t i = 0; i < o->n && row < g_rows;) {
        int len;
        uint32_t c = uutf8_decode(o->b + i, o->n - i > 4 ? 4 : (int)(o->n - i), &len);
        if (c == 0x1b) {   // CSI ... letter; any other escape, its one character
            i++;
            if (i < o->n && o->b[i] == '[') {
                do i++; while (i < o->n && (unsigned char)o->b[i] < 0x40);
            }
            i++;
            continue;
        }
        i += (size_t)(len > 0 ? len : 1);
        if (c == '\n') { row++; col = 0; continue; }
        if (c == '\t') { col = (col | 7) + 1; if (col >= g_cols) { row++; col = 0; } continue; }
        if (c == '\r') { col = 0; continue; }
        if (c < 0x20 || c == 0x7f) continue;
        int w = uwcwidth(c);
        if (col + w > g_cols) { row++; col = 0; if (row >= g_rows) break; }
        g_now[row * g_cols + col] = c;
        if (w == 2) g_now[row * g_cols + col + 1] = CONT;
        col += w;
    }
}

static int resize(struct uscreen *s) {
    int rows = s->rows - (o_notitle ? 0 : 2);
    g_rows = rows > 0 ? rows : 1;
    g_cols = s->cols > 1 ? s->cols : 1;
    size_t n = (size_t)(g_rows * g_cols);
    free(g_now);
    free(g_was);
    g_now = calloc(n, sizeof *g_now);
    g_was = calloc(n, sizeof *g_was);
    g_had = 0;
    return g_now && g_was;
}

static void title(struct uscreen *s, const char *line, double every) {
    char when[48], left[64];
    time_t now = time(0);
    struct tm tm;
    localtime_r(&now, &tm);
    udate_format_tm(when, sizeof when, &tm, UDATE_DATE | UDATE_TIME | UDATE_SECONDS);
    int room = s->cols - 1 - uutf8_count(when, -1);
    int used = snprintf(left, sizeof left, "Every %.1f s: ", every);
    if (used < room) {
        uscreen_puts(s, left);
        for (int len; *line && used + 2 < room; line += len) {
            uint32_t c = uutf8_decode(line, -1, &len);
            if (used + uwcwidth(c) + 2 > room) break;
            uscreen_add(s, line, len);
            used += uwcwidth(c);
        }
        uscreen_printf(s, "%*s%s", room - used, "", when);
    }
    uscreen_eol(s, 0);
    uscreen_eol(s, 0);
}

static void paint(struct uscreen *s, const char *line, double every) {
    uscreen_begin(s);
    if (!o_notitle) title(s, line, every);
    for (int r = 0; r < g_rows; r++) {
        const uint32_t *now = g_now + r * g_cols, *was = g_was + r * g_cols;
        int end = g_cols, marked = 0;
        while (end > 0 && !now[end - 1] && !(o_diff && g_had && was[end - 1])) end--;
        if (r == g_rows - 1 && end >= g_cols) end = g_cols - 1;   // uscreen.h: the last cell scrolls
        for (int c = 0; c < end; c++) {
            if (now[c] == CONT) continue;
            int differs = o_diff && g_had && now[c] != was[c];
            if (differs != marked) uscreen_puts(s, differs ? "\x1b[7m" : "\x1b[27m");
            marked = differs;
            char u[4];
            uscreen_add(s, now[c] ? u : " ", now[c] ? uutf8_encode(now[c], u) : 1);
        }
        if (marked) uscreen_puts(s, "\x1b[27m");
        uscreen_eol(s, r == g_rows - 1);
    }
    uscreen_flush(s);
}

int main(int argc, char **argv) {
    setlocale(LC_ALL, "");
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (!a.argc) return uargs_error(&PROG, "no command given");
    double every = 2;
    if (o_every) {
        char *e;
        every = strtod(o_every, &e);
        if (!*o_every || *e || !(every >= 0 && every <= 86400))
            return uargs_error(&PROG, "not a number of seconds: '%s'", o_every);
        if (every < 0.1) every = 0.1;
    }
    size_t n = 1;
    for (int i = 0; i < a.argc; i++) n += strlen(a.argv[i]) + 1;
    char *line = calloc(n, 1);
    if (!line) { fprintf(stderr, "watch: out of memory\n"); return 1; }
    for (int i = 0; i < a.argc; i++) { if (i) strlcat(line, " ", n); strlcat(line, a.argv[i], n); }

    struct uscreen s;
    if (uscreen_open(&s) != 0) { fprintf(stderr, "watch: needs a terminal\n"); return 1; }
    struct out now = { 0 }, first = { 0 };
    int code = 0, ran = 0, ok = resize(&s);
    while (ok) {
        uint64_t due = sys_monotonic_ns() + (uint64_t)(every * 1e9);
        if (!run(line, &now)) break;
        if (o_errexit && now.status) { code = now.status; break; }
        if (o_chgexit && ran && (now.n != first.n || memcmp(now.b, first.b, now.n))) break;
        if (o_chgexit && !ran) { first = now; memset(&now, 0, sizeof now); }
        lay_out(o_chgexit && !ran ? &first : &now);
        ran = 1;
        paint(&s, line, every);
        int stop = 0;
        for (uint64_t t; !stop && (t = sys_monotonic_ns()) < due;) {
            uint64_t ms = (due - t) / 1000000 + 1;
            int k = uscreen_key(&s, ms > 25000 ? 25000 : (int)ms);
            if (k == 'q' || k == USCREEN_QUIT || k == USCREEN_GONE) stop = 1;
            else if (k == USCREEN_RESIZE && uscreen_resized(&s)) {
                ok = resize(&s);
                if (!ok) break;
                lay_out(now.b ? &now : &first);
                paint(&s, line, every);
            }
        }
        if (stop || !ok) break;
        uint32_t *t = g_was;
        g_was = g_now;
        g_now = t;
        g_had = 1;
    }
    uscreen_close(&s);
    if (!ok) { fprintf(stderr, "watch: out of memory\n"); return 1; }
    if (code) {
        if (now.n) fwrite(now.b, 1, now.n, stdout);
        fprintf(stderr, "watch: the command exited with status %d\n", code);
    }
    return code;
}
