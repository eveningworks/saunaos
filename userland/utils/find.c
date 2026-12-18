// find -- walk folders, test each file against an expression, act on
// the ones that pass.
//
// GNU find's grammar, the everyday part of it: tests (-name -iname -path
// -ipath -type -size -mtime -mmin -newer -empty), operators (! -a -o and
// parentheses, AND implied between neighbours), actions (-print -print0
// -exec ... ; and + -delete -prune -quit) and -maxdepth/-mindepth/-depth.
// An expression with no action prints what passes, as GNU's does.
//
// THE WALK IS base/uwalk.h's, the File Manager's search and folder sizes
// walk, with its post-order visit for -depth and -delete (a folder is
// removed after its contents). A symlink cannot be told from its target
// here (lstat() is stat(), <sys/stat.h>), so -type l never matches and a
// link to a folder is walked as one.
#include "base/uargs.h"
#include "base/ulistdir.h"
#include "base/uwalk.h"
#include <errno.h>
#include <fnmatch.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static const struct uargs_prog PROG = {
    .name = "find",
    .usage = "[PATH]... [EXPRESSION]",
    .summary = "Walk each PATH (default: the current folder) and act on every file the\n"
               "EXPRESSION holds true for -- print it, unless the expression says otherwise.",
    .notes = "Tests:     -name PAT  -iname PAT  -path PAT  -ipath PAT  -type [fdc]  -empty\n"
             "           -size [+-]N[ckMG]  -mtime [+-]DAYS  -mmin [+-]MIN  -newer FILE\n"
             "Operators: ( EXPR )  ! EXPR  EXPR -a EXPR  EXPR -o EXPR   (also -not -and -or)\n"
             "Actions:   -print  -print0  -exec CMD {} ;  -exec CMD {} +  -delete  -prune  -quit\n"
             "Options:   -maxdepth N  -mindepth N  -depth\n"
             "+N is more than N, -N less than N. -size counts 512-byte blocks without a unit.\n"
             "  find . -name '*.c'    find /tmp -type f -mtime +7 -delete\n"
             "  find . -name '*.o' -o -name '*.tmp'    find . -type f -print0 | xargs -0 wc -l",
    .first_operand_ends_options = 1,
};

enum op {
    N_AND, N_OR, N_NOT, N_TRUE, N_FALSE, N_NAME, N_INAME, N_PATH, N_IPATH, N_TYPE,
    N_SIZE, N_MTIME, N_MMIN, N_NEWER, N_EMPTY, N_PRINT, N_PRINT0, N_EXEC, N_EXECPLUS,
    N_DELETE, N_PRUNE, N_QUIT,
};

struct batch { char **paths; int n, cap; size_t bytes; };

struct node {
    enum op op;
    struct node *a, *b;
    const char *s;       // a pattern, the -type letters
    char cmp;            // '+', '-' or '=' for a number
    long long n, unit;
    time_t t;            // -newer's reference
    char **argv;         // -exec's template, NULL-terminated
    int argc;
    struct batch *batch; // -exec ... +
};

struct info {
    const char *path, *name;
    int is_dir, is_dev, depth;
    unsigned long long size;
    time_t mtime;
};

static char **g_tok;
static int g_ntok, g_pos;
static long g_maxdepth = -1, g_mindepth = 0;
static int g_depth_first, g_status, g_quit, g_prune;
static time_t g_now;
static struct node *g_execplus[64];
static int g_nexecplus;

static void die(const char *fmt, const char *arg) {
    fprintf(stderr, "find: ");
    fprintf(stderr, fmt, arg);
    fprintf(stderr, "\n");
    exit(1);
}

static struct node *mk(enum op op, struct node *a, struct node *b) {
    struct node *n = calloc(1, sizeof *n);
    if (!n) die("%s", "out of memory");
    n->op = op;
    n->a = a;
    n->b = b;
    return n;
}

static const char *peek(void) { return g_pos < g_ntok ? g_tok[g_pos] : 0; }

static const char *need_arg(const char *pred) {
    if (g_pos >= g_ntok) die("missing argument to '%s'", pred);
    return g_tok[g_pos++];
}

// [+-]N with an optional unit letter from `units` (each letter's size
// in `sizes`); returns 0 for anything else.
static int parse_number(const char *s, struct node *n, const char *units, const long long *sizes) {
    n->cmp = '=';
    if (*s == '+' || *s == '-') n->cmp = *s++;
    if (*s < '0' || *s > '9') return 0;
    char *e;
    errno = 0;
    n->n = strtoll(s, &e, 10);
    if (errno) return 0;
    n->unit = sizes[0];
    if (*e) {
        const char *u = strchr(units, *e);
        if (!u || e[1]) return 0;
        n->unit = sizes[u - units];
    }
    return 1;
}

static struct node *parse_or(void);

static struct node *parse_exec(const char *pred) {
    struct node *n = mk(N_EXEC, 0, 0);
    int start = g_pos;
    while (g_pos < g_ntok && strcmp(g_tok[g_pos], ";") &&
           !(!strcmp(g_tok[g_pos], "+") && g_pos > start && !strcmp(g_tok[g_pos - 1], "{}")))
        g_pos++;
    if (g_pos >= g_ntok) die("missing argument to '%s': end it with ';' or '{} +'", pred);
    n->argc = g_pos - start;
    if (n->argc == 0) die("'%s' names no command", pred);
    n->argv = calloc((size_t)n->argc + 1, sizeof *n->argv);
    if (!n->argv) die("%s", "out of memory");
    for (int i = 0; i < n->argc; i++) n->argv[i] = g_tok[start + i];
    if (!strcmp(g_tok[g_pos++], "+")) {
        n->op = N_EXECPLUS;
        n->argc--;                       // the {} itself: the paths go there
        n->argv[n->argc] = 0;
        n->batch = calloc(1, sizeof *n->batch);
        if (!n->batch || g_nexecplus == (int)(sizeof g_execplus / sizeof *g_execplus))
            die("%s", "too many '-exec ... +'");
        g_execplus[g_nexecplus++] = n;
    }
    return n;
}

static struct node *parse_primary(void) {
    const char *t = peek();
    if (!t) die("%s", "expected an expression at the end");
    g_pos++;
    if (!strcmp(t, "(")) {
        struct node *n = parse_or();
        if (!peek() || strcmp(peek(), ")")) die("%s", "a '(' has no ')'");
        g_pos++;
        return n;
    }
    static const struct { const char *name; enum op op; } plain[] = {
        { "-true", N_TRUE }, { "-false", N_FALSE }, { "-empty", N_EMPTY }, { "-print", N_PRINT },
        { "-print0", N_PRINT0 }, { "-delete", N_DELETE }, { "-prune", N_PRUNE }, { "-quit", N_QUIT },
        { "-name", N_NAME }, { "-iname", N_INAME }, { "-path", N_PATH }, { "-wholename", N_PATH },
        { "-ipath", N_IPATH }, { "-type", N_TYPE },
    };
    for (size_t i = 0; i < sizeof plain / sizeof *plain; i++) {
        if (strcmp(t, plain[i].name)) continue;
        struct node *n = mk(plain[i].op, 0, 0);
        if (n->op >= N_NAME && n->op <= N_TYPE) n->s = need_arg(t);
        if (n->op == N_DELETE) g_depth_first = 1;
        if (n->op == N_TYPE)
            for (const char *c = n->s; *c; c++)
                if (!strchr("fdclpsb,", *c)) die("unknown -type '%s': use f, d or c", n->s);
        return n;
    }
    if (!strcmp(t, "-maxdepth") || !strcmp(t, "-mindepth")) {
        const char *v = need_arg(t);
        char *e;
        long d = strtol(v, &e, 10);
        if (!*v || *e || d < 0) die("invalid depth '%s'", v);
        if (t[2] == 'a') g_maxdepth = d;
        else g_mindepth = d;
        return mk(N_TRUE, 0, 0);
    }
    if (!strcmp(t, "-depth")) {
        g_depth_first = 1;
        return mk(N_TRUE, 0, 0);
    }
    if (!strcmp(t, "-size")) {
        struct node *n = mk(N_SIZE, 0, 0);
        static const long long sizes[] = { 512, 1, 2, 512, 1024, 1024 * 1024, 1024 * 1024 * 1024 };
        const char *v = need_arg(t);
        if (!parse_number(v, n, "\x01" "cwbkMG", sizes)) die("invalid -size '%s'", v);
        return n;
    }
    if (!strcmp(t, "-mtime") || !strcmp(t, "-mmin")) {
        struct node *n = mk(t[2] == 't' ? N_MTIME : N_MMIN, 0, 0);
        static const long long one[] = { 1 };
        const char *v = need_arg(t);
        if (!parse_number(v, n, "", one)) die("invalid number '%s'", v);
        return n;
    }
    if (!strcmp(t, "-newer")) {
        struct node *n = mk(N_NEWER, 0, 0);
        const char *f = need_arg(t);
        struct stat st;
        if (stat(f, &st) < 0) die("-newer: %s", strerror(errno));
        n->t = st.st_mtim.tv_sec;
        return n;
    }
    if (!strcmp(t, "-exec")) return parse_exec(t);
    if (!strcmp(t, ")")) die("%s", "a ')' with no '('");
    die("unknown predicate '%s'", t);
    return 0;
}

static struct node *parse_not(void) {
    const char *t = peek();
    if (t && (!strcmp(t, "!") || !strcmp(t, "-not"))) {
        g_pos++;
        return mk(N_NOT, parse_not(), 0);
    }
    return parse_primary();
}

static struct node *parse_and(void) {
    struct node *n = parse_not();
    for (const char *t; (t = peek()) && strcmp(t, ")") && strcmp(t, "-o") && strcmp(t, "-or");) {
        if (!strcmp(t, "-a") || !strcmp(t, "-and")) g_pos++;
        n = mk(N_AND, n, parse_not());
    }
    return n;
}

static struct node *parse_or(void) {
    struct node *n = parse_and();
    while (peek() && (!strcmp(peek(), "-o") || !strcmp(peek(), "-or"))) {
        g_pos++;
        n = mk(N_OR, n, parse_and());
    }
    return n;
}

static int has_action(const struct node *n) {
    if (!n) return 0;
    if (n->op == N_PRINT || n->op == N_PRINT0 || n->op == N_EXEC || n->op == N_EXECPLUS ||
        n->op == N_DELETE)
        return 1;
    return has_action(n->a) || has_action(n->b);
}

static int run(char **argv) {
    fflush(stdout);
    pid_t pid;
    int err = posix_spawnp(&pid, argv[0], 0, 0, argv, environ);
    if (err) {
        fprintf(stderr, "find: %s: %s\n", argv[0], strerror(err));
        return -1;
    }
    int st;
    if (waitpid(pid, &st, 0) < 0) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

// Every "{}" in a template argument becomes the path, as GNU find does.
static char *substitute(const char *arg, const char *path) {
    size_t pl = strlen(path), n = strlen(arg) + 1;
    for (const char *p = arg; (p = strstr(p, "{}")); p += 2) n += pl;
    char *out = malloc(n), *o = out;
    if (!out) die("%s", "out of memory");
    for (const char *p = arg; *p;) {
        if (p[0] == '{' && p[1] == '}') { memcpy(o, path, pl); o += pl; p += 2; }
        else *o++ = *p++;
    }
    *o = 0;
    return out;
}

static void flush_batch(struct node *n) {
    struct batch *b = n->batch;
    if (!b->n) return;
    char **argv = malloc((size_t)(n->argc + b->n + 1) * sizeof *argv);
    if (!argv) die("%s", "out of memory");
    for (int i = 0; i < n->argc; i++) argv[i] = n->argv[i];
    for (int i = 0; i < b->n; i++) argv[n->argc + i] = b->paths[i];
    argv[n->argc + b->n] = 0;
    if (run(argv) != 0) g_status = 1;
    for (int i = 0; i < b->n; i++) free(b->paths[i]);
    free(argv);
    b->n = 0;
    b->bytes = 0;
}

#define BATCH_BYTES (128 * 1024)   // half of SPAWN_ARGS_MAX, the kernel's

static int compare(const struct node *n, long long v) {
    return n->cmp == '+' ? v > n->n : n->cmp == '-' ? v < n->n : v == n->n;
}

static int eval(struct node *n, const struct info *f) {
    // dispatch-ok: one case per node of the expression grammar, which is closed
    switch (n->op) {
    case N_AND: return eval(n->a, f) && eval(n->b, f);
    case N_OR: return eval(n->a, f) || eval(n->b, f);
    case N_NOT: return !eval(n->a, f);
    case N_TRUE: return 1;
    case N_FALSE: return 0;
    case N_NAME: return fnmatch(n->s, f->name, 0) == 0;
    case N_INAME: return fnmatch(n->s, f->name, FNM_CASEFOLD) == 0;
    case N_PATH: return fnmatch(n->s, f->path, 0) == 0;
    case N_IPATH: return fnmatch(n->s, f->path, FNM_CASEFOLD) == 0;
    case N_TYPE: {
        char kind = f->is_dir ? 'd' : f->is_dev ? 'c' : 'f';
        return strchr(n->s, kind) != 0;
    }
    case N_SIZE: return compare(n, (long long)((f->size + (unsigned long long)n->unit - 1) / (unsigned long long)n->unit));
    case N_MTIME: return compare(n, (long long)((g_now - f->mtime) / 86400));
    case N_MMIN: return compare(n, (long long)((g_now - f->mtime) / 60));
    case N_NEWER: return f->mtime > n->t;
    case N_EMPTY: return f->is_dir ? ulistdir_any(f->path) == 0 : !f->is_dev && f->size == 0;
    case N_PRINT: printf("%s\n", f->path); return 1;
    case N_PRINT0: fputs(f->path, stdout); putchar('\0'); return 1;
    case N_PRUNE: if (!g_depth_first) g_prune = 1; return 1;
    case N_QUIT: g_quit = 1; return 1;
    case N_DELETE:
        if (!strcmp(f->path, ".")) return 1;   // GNU leaves the start folder "." alone
        if ((f->is_dir ? rmdir(f->path) : unlink(f->path)) == 0) return 1;
        fprintf(stderr, "find: cannot delete '%s': %s\n", f->path, strerror(errno));
        g_status = 1;
        return 0;
    case N_EXEC: {
        char **argv = calloc((size_t)n->argc + 1, sizeof *argv);
        if (!argv) die("%s", "out of memory");
        for (int i = 0; i < n->argc; i++) argv[i] = substitute(n->argv[i], f->path);
        int ok = run(argv) == 0;
        for (int i = 0; i < n->argc; i++) free(argv[i]);
        free(argv);
        return ok;
    }
    case N_EXECPLUS: {
        struct batch *b = n->batch;
        size_t len = strlen(f->path) + 1;
        if (b->n && b->bytes + len > BATCH_BYTES) flush_batch(n);
        if (b->n == b->cap) {
            b->cap = b->cap ? b->cap * 2 : 64;
            char **p = realloc(b->paths, (size_t)b->cap * sizeof *p);
            if (!p) die("%s", "out of memory");
            b->paths = p;
        }
        if (!(b->paths[b->n++] = strdup(f->path))) die("%s", "out of memory");
        b->bytes += len;
        return 1;
    }
    }
    return 0;
}

static struct node *g_expr;

static void visit(const struct info *f) {
    if (f->depth < g_mindepth || g_quit) return;
    eval(g_expr, f);
}

static time_t from_rtc(const struct rtc_time *r) {
    struct tm tm = { 0 };
    tm.tm_year = r->year - 1900;
    tm.tm_mon = r->month - 1;
    tm.tm_mday = r->day;
    tm.tm_hour = r->hour;
    tm.tm_min = r->minute;
    tm.tm_sec = r->second;
    return timegm(&tm);
}

static const char *last_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s && s[1] ? s + 1 : path;
}

static int stat_info(const char *path, const char *shown, int depth, struct info *f) {
    struct stat st;
    if (stat(path, &st) < 0) return -1;
    f->path = shown;
    f->name = last_name(path);
    f->is_dir = S_ISDIR(st.st_mode);
    f->is_dev = S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode);
    f->size = f->is_dir ? 0 : (unsigned long long)st.st_size;
    f->mtime = st.st_mtim.tv_sec;
    f->depth = depth;
    return 0;
}

static struct uwalk g_walk;
static const char *g_root;
static unsigned g_unreadable;

static int walk_fn(void *ctx, const char *path, const struct ulist_entry *e) {
    (void)ctx;
    if (!e) {   // leaving a folder: its contents are done
        int depth = g_walk.depth - 1;
        if (g_walk.unreadable != g_unreadable) {
            fprintf(stderr, "find: %s: %s\n", depth ? path : g_root, strerror(errno));
            g_unreadable = g_walk.unreadable;
            g_status = 1;
        }
        if (g_depth_first) {
            struct info f;
            if (stat_info(path, depth ? path : g_root, depth, &f) == 0) visit(&f);
        }
        return g_quit ? -1 : 0;
    }
    struct info f = { path, e->name, (int)e->is_dir, (int)e->is_dev, g_walk.depth, e->size,
                      from_rtc(&e->modified) };
    int descend = e->is_dir && (g_maxdepth < 0 || f.depth < g_maxdepth) && g_walk.depth < UWALK_DEPTH;
    g_prune = 0;
    if (!g_depth_first || !descend) visit(&f);   // a folder walked into waits for its post visit
    if (g_quit) return -1;
    return descend && !g_prune;
}

static void find_root(const char *root) {
    struct info f;
    if (stat_info(root, root, 0, &f) < 0) {
        fprintf(stderr, "find: %s: %s\n", root, strerror(errno));
        g_status = 1;
        return;
    }
    // The start point's name is its last component, trailing slashes
    // aside ("/" and "." stay themselves).
    static char name[ULIST_NAME_MAX];
    size_t n = strlen(root);
    while (n > 1 && root[n - 1] == '/') n--;
    size_t b = n;
    while (b > 0 && root[b - 1] != '/') b--;
    if (b == n) b = 0;   // "/" alone
    snprintf(name, sizeof name, "%.*s", (int)(n - b), root + b);
    f.name = name;
    int walk = f.is_dir && g_maxdepth != 0;
    if (!f.is_dir || !g_depth_first || !walk) {
        g_prune = 0;
        visit(&f);
        if (g_prune || !walk) return;
    }
    g_root = root;
    if (!uwalk_begin(&g_walk, root)) {
        fprintf(stderr, "find: %s: %s\n", root, strerror(errno));
        g_status = 1;
        return;
    }
    g_walk.post = 1;   // for the unreadable folders, and -depth's visits
    g_walk.snapshot = 1;   // -delete and -exec rm change the folder being listed
    g_unreadable = 0;
    while (uwalk_step(&g_walk, walk_fn, 0)) {}
    if (g_walk.too_deep) {
        fprintf(stderr, "find: %s: %u folders more than %d levels down were not walked into\n",
                root, g_walk.too_deep, UWALK_DEPTH);
        g_status = 1;
    }
    if (g_walk.nomem) {
        fprintf(stderr, "find: %s: out of memory; the walk stopped partway\n", root);
        g_status = 1;
    }
    uwalk_end(&g_walk);
}

int main(int argc, char **argv) {
    struct uargs a;
    // --help and --version only; everything else is the expression's.
    if (argc > 1 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        uargs_parse(&a, &PROG, 2, argv);
        return a.status;
    }
    int first = 1;
    while (first < argc && !(argv[first][0] == '-' && argv[first][1]) && strcmp(argv[first], "(") &&
           strcmp(argv[first], "!"))
        first++;
    g_tok = argv + first;
    g_ntok = argc - first;
    g_expr = g_ntok ? parse_or() : mk(N_TRUE, 0, 0);
    if (g_pos < g_ntok) die("unexpected '%s'", g_tok[g_pos]);
    if (!has_action(g_expr)) g_expr = mk(N_AND, g_expr, mk(N_PRINT, 0, 0));
    g_now = time(0);

    if (first == 1) find_root(".");
    for (int i = 1; i < first && !g_quit; i++) find_root(argv[i]);
    for (int i = 0; i < g_nexecplus; i++) flush_batch(g_execplus[i]);
    if (fflush(stdout)) g_status = 1;
    return g_status;
}
