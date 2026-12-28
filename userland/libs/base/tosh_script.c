// The builtins a script does its work with: test, printf, read, getopts,
// echo, ulimit. There is no /bin/test or /bin/printf here: `[ -f x ]` in a
// loop would be a process each time round, so every shell has them inside.
#include "base/tosh_internal.h"
#include "base/uecho.h"
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

// Bytes being gathered -- a NUL among them, so not a string.
struct bytes { char *b; size_t n, cap; int oom; };

static void add(struct bytes *o, const char *s, size_t n) {
    if (o->n + n > o->cap) {
        size_t cap = o->cap ? o->cap : 128;
        while (cap < o->n + n) cap *= 2;
        char *b = realloc(o->b, cap);
        if (!b) { o->oom = 1; return; }
        o->b = b;
        o->cap = cap;
    }
    if (n) memcpy(o->b + o->n, s, n);
    o->n += n;
}

static int print(struct tosh *sh, const char *who, struct bytes *o) {
    int rc = o->oom ? tosh_complain(sh, who, "out of memory") : 0;
    if (!rc && tosh_put(sh, 1, o->b, o->n) < 0) rc = tosh_complain(sh, who, "cannot write: ", strerror(errno));
    free(o->b);
    return rc;
}

// /bin/echo's own code, in one write, so two processes' lines do not mix.
int tosh_bi_echo(struct tosh *sh, char **argv, int argc) {
    size_t n;
    char *text = uecho_text(argv, argc, &n);
    if (!text) return tosh_complain(sh, "echo", "out of memory");
    int rc = tosh_put(sh, 1, text, n) < 0 ? tosh_complain(sh, "echo", "cannot write: ", strerror(errno)) : 0;
    free(text);
    return rc;
}

// --- test -----------------------------------------------------------------------

struct test { struct tosh *sh; char **v; int i, n, bad; };

static int test_bad(struct test *t, const char *a, const char *b) {
    if (!t->bad) tosh_complain(t->sh, "test", a, b);
    t->bad = 1;
    return 0;
}

static intmax_t test_int(struct test *t, const char *s) {
    char *end;
    errno = 0;
    intmax_t v = strtoimax(s, &end, 10);
    int any = end != s;
    while (*end == ' ' || *end == '\t') end++;
    if (!any || *end || errno) test_bad(t, s, ": expected a number");
    return v;
}

// stat(), of the command's own descriptor where the name is one's.
static int test_stat(struct test *t, const char *path, struct stat *st) {
    int k = tosh_dev_fd(path);
    if (k < 0) return stat(path, st) == 0;
    return t->sh->io[k] >= 0 && fstat(t->sh->io[k], st) == 0;
}

static int newer(const struct stat *a, const struct stat *b) {
    if (a->st_mtim.tv_sec != b->st_mtim.tv_sec) return a->st_mtim.tv_sec > b->st_mtim.tv_sec;
    return a->st_mtim.tv_nsec > b->st_mtim.tv_nsec;
}

enum { Q_NONE, Q_EQ, Q_NE, Q_LT, Q_GT, Q_IEQ, Q_INE, Q_ILT, Q_ILE, Q_IGT, Q_IGE, Q_NT, Q_OT, Q_EF };

static int binary_op(const char *s) {
    static const struct { const char *s; int op; } OP[] = {
        { "=", Q_EQ }, { "!=", Q_NE }, { "<", Q_LT }, { ">", Q_GT }, { "-eq", Q_IEQ }, { "-ne", Q_INE },
        { "-lt", Q_ILT }, { "-le", Q_ILE }, { "-gt", Q_IGT }, { "-ge", Q_IGE },
        { "-nt", Q_NT }, { "-ot", Q_OT }, { "-ef", Q_EF },
    };
    for (size_t i = 0; i < sizeof OP / sizeof OP[0]; i++) if (strcmp(OP[i].s, s) == 0) return OP[i].op;
    return Q_NONE;
}

static int test_binary(struct test *t, const char *a, int op, const char *b) {
    if (op >= Q_IEQ && op <= Q_IGE) {
        intmax_t x = test_int(t, a), y = test_int(t, b);
        switch (op) {
        case Q_IEQ: return x == y;
        case Q_INE: return x != y;
        case Q_ILT: return x < y;
        case Q_ILE: return x <= y;
        case Q_IGT: return x > y;
        default:    return x >= y;
        }
    }
    if (op >= Q_NT) {
        struct stat x, y;
        int hx = test_stat(t, a, &x), hy = test_stat(t, b, &y);
        if (op == Q_EF) return hx && hy && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
        if (op == Q_NT) return hx && (!hy || newer(&x, &y));
        return hy && (!hx || newer(&y, &x));
    }
    int c = strcmp(a, b);
    return op == Q_EQ ? c == 0 : op == Q_NE ? c != 0 : op == Q_LT ? c < 0 : c > 0;
}

#define UNARY "bcdefghknprstuwxzGLOS"

static int test_unary(struct test *t, char op, const char *a) {
    struct stat st;
    switch (op) {
    case 'n': return *a != '\0';
    case 'z': return *a == '\0';
    case 'r': return access(a, R_OK) == 0;
    case 'w': return access(a, W_OK) == 0;
    case 'x': return access(a, X_OK) == 0;
    case 't': {
        intmax_t fd = test_int(t, a);
        return !t->bad && fd >= 0 && fd < 10 && t->sh->io[fd] >= 0 && isatty(t->sh->io[fd]);
    }
    case 'h': case 'L': return lstat(a, &st) == 0 && S_ISLNK(st.st_mode);
    }
    if (!test_stat(t, a, &st)) return 0;
    switch (op) {
    case 'e': return 1;
    case 'f': return S_ISREG(st.st_mode);
    case 'd': return S_ISDIR(st.st_mode);
    case 'b': return S_ISBLK(st.st_mode);
    case 'c': return S_ISCHR(st.st_mode);
    case 'p': return S_ISFIFO(st.st_mode);
    case 'S': return S_ISSOCK(st.st_mode);
    case 's': return st.st_size > 0;
    case 'u': return (st.st_mode & S_ISUID) != 0;
    case 'g': return (st.st_mode & S_ISGID) != 0;
    case 'k': return (st.st_mode & S_ISVTX) != 0;
    case 'O': return st.st_uid == geteuid();
    case 'G': return st.st_gid == getegid();
    }
    return 0;
}

static int test_or(struct test *t);

// **HOW MANY WORDS ARE LEFT DECIDES WHAT `-f` OR `!` IS** (POSIX): three
// with an operator in the middle are a comparison whatever they look like,
// so `[ "$x" = y ]` holds for an $x of `-f` or `(`.
static int test_primary(struct test *t) {
    int left = t->n - t->i;
    char **v = t->v + t->i;
    if (left <= 0) return test_bad(t, "something is missing", "");
    if (left >= 3 && binary_op(v[1])) {
        t->i += 3;
        return test_binary(t, v[0], binary_op(v[1]), v[2]);
    }
    if (left >= 2 && strcmp(v[0], "!") == 0) { t->i++; return !test_primary(t); }
    if (left >= 2 && strcmp(v[0], "(") == 0) {
        t->i++;
        int r = test_or(t);
        if (t->i < t->n && strcmp(t->v[t->i], ")") == 0) { t->i++; return r; }
        return test_bad(t, "a `)` is missing", "");
    }
    if (left >= 2 && v[0][0] == '-' && v[0][1] && !v[0][2] && strchr(UNARY, v[0][1])) {
        t->i += 2;
        return test_unary(t, v[0][1], v[1]);
    }
    t->i++;
    return *v[0] != '\0';
}

static int test_and(struct test *t) {
    int r = test_primary(t);
    while (!t->bad && t->i < t->n && strcmp(t->v[t->i], "-a") == 0) { t->i++; r = test_primary(t) && r; }
    return r;
}

static int test_or(struct test *t) {
    int r = test_and(t);
    while (!t->bad && t->i < t->n && strcmp(t->v[t->i], "-o") == 0) { t->i++; r = test_and(t) || r; }
    return r;
}

int tosh_bi_test(struct tosh *sh, char **argv, int argc) {
    if (strcmp(argv[0], "[") == 0) {
        if (strcmp(argv[argc - 1], "]") != 0) { tosh_complain(sh, "[", "the `]` is missing"); return TOSH_ST_SYNTAX; }
        argc--;
    }
    if (argc < 2) return 1;
    struct test t = { sh, argv, 1, argc, 0 };
    int r = test_or(&t);
    if (!t.bad && t.i < t.n) test_bad(&t, argv[t.i], ": not expected here");
    return t.bad ? TOSH_ST_SYNTAX : !r;
}

// --- printf ---------------------------------------------------------------------

struct pf { struct tosh *sh; char **arg; int n, i, rc, stop; struct bytes o; };

// One backslash sequence at `s` (past the backslash) into the output: the
// bytes it took. `in_b`: `%b`'s, which is echo -e's; a format's has `\"`
// and `\'` too, and no `\c`.
static int pf_escape(struct pf *p, const char *s, int in_b) {
    char c = *s;
    int n = !in_b && (c == '"' || c == '\'') ? 1 : uecho_escape(s, !in_b, &c);
    if (n < 0) { p->stop = 1; return 1; }
    add(&p->o, n ? &c : "\\", 1);
    return n;
}

static const char *pf_arg(struct pf *p) { return p->i < p->n ? p->arg[p->i++] : 0; }

static void pf_number_error(struct pf *p, const char *s) {
    p->rc = tosh_complain(p->sh, "printf", s, ": expected a number");
}

// `"A` and `'A` are the character's code (POSIX).
static intmax_t pf_int(struct pf *p, int is_unsigned) {
    const char *s = pf_arg(p);
    if (!s || !*s) return 0;
    if (*s == '"' || *s == '\'') return (unsigned char)s[1];
    char *end;
    errno = 0;
    intmax_t v = is_unsigned && *s != '-' ? (intmax_t)strtoumax(s, &end, 0) : strtoimax(s, &end, 0);
    if (end == s || *end || errno) pf_number_error(p, s);
    return v;
}

static double pf_double(struct pf *p) {
    const char *s = pf_arg(p);
    if (!s || !*s) return 0;
    if (*s == '"' || *s == '\'') return (unsigned char)s[1];
    char *end;
    double v = strtod(s, &end);
    if (end == s || *end) pf_number_error(p, s);
    return v;
}

static void pf_out(struct pf *p, const char *spec, ...) {
    va_list ap;
    va_start(ap, spec);
    int n = vsnprintf(0, 0, spec, ap);
    va_end(ap);
    char *b = n >= 0 ? malloc((size_t)n + 1) : 0;
    if (!b) { p->o.oom = 1; return; }
    va_start(ap, spec);
    vsnprintf(b, (size_t)n + 1, spec, ap);
    va_end(ap);
    add(&p->o, b, (size_t)n);
    free(b);
}

// A width or a precision: digits, or `*` for an argument. -1 when absent.
static int pf_count(struct pf *p, const char **s) {
    if (**s == '*') { (*s)++; return (int)pf_int(p, 0); }
    int v = -1;
    for (; **s >= '0' && **s <= '9'; (*s)++) if (v < 100000) v = (v < 0 ? 0 : v) * 10 + (**s - '0');
    return v;
}

// One `%` conversion at `s` (past the `%`): what follows it, NULL when bad.
static const char *pf_convert(struct pf *p, const char *s) {
    char spec[16];
    int n = 0;
    spec[n++] = '%';
    while (*s && strchr("-+ #0", *s)) { if (n < 7) spec[n++] = *s; s++; }
    int width = pf_count(p, &s), prec = -1;
    if (width < -1) { width = -width; spec[n++] = '-'; }
    if (*s == '.') { s++; prec = pf_count(p, &s); if (prec < 0) prec = 0; }
    if (width < 0) width = 0;
    spec[n++] = '*';
    spec[n++] = '.';
    spec[n++] = '*';         // a negative precision is none, as C has it
    char c = *s;
    switch (c) {
    case 'd': case 'i': case 'o': case 'u': case 'x': case 'X':
        spec[n++] = 'j';
        spec[n++] = c;
        spec[n] = '\0';
        pf_out(p, spec, width, prec, pf_int(p, c != 'd' && c != 'i'));
        break;
    case 'e': case 'E': case 'f': case 'F': case 'g': case 'G':
        spec[n++] = c;
        spec[n] = '\0';
        pf_out(p, spec, width, prec, pf_double(p));
        break;
    case 'c': case 's': {
        const char *a = pf_arg(p);
        spec[n++] = 's';
        spec[n] = '\0';
        pf_out(p, spec, width, c == 'c' ? 1 : prec, a ? a : "");
        break;
    }
    case 'b': {
        const char *a = pf_arg(p);
        size_t from = p->o.n;
        for (; a && *a && !p->stop; a++) {
            if (*a == '\\') a += pf_escape(p, a + 1, 1); else add(&p->o, a, 1);
        }
        size_t len = p->o.n - from;
        if (prec >= 0 && len > (size_t)prec) { p->o.n = from + (size_t)prec; len = (size_t)prec; }
        if ((size_t)width > len && !p->o.oom) {
            size_t pad = (size_t)width - len;
            int left = strchr(spec, '-') != 0;
            for (size_t i = 0; i < pad; i++) add(&p->o, " ", 1);
            if (!left && !p->o.oom) {
                memmove(p->o.b + from + pad, p->o.b + from, len);
                memset(p->o.b + from, ' ', pad);
            }
        }
        break;
    }
    default: {
        char bad[3] = { '%', c, 0 };
        p->rc = tosh_complain(p->sh, "printf", bad, ": no such conversion");
        return 0;
    }
    }
    return s + 1;
}

int tosh_bi_printf(struct tosh *sh, char **argv, int argc) {
    if (argc < 2) { tosh_complain(sh, "printf", "usage: printf FORMAT [ARGUMENT...]"); return TOSH_ST_SYNTAX; }
    struct pf p = { .sh = sh, .arg = argv + 2, .n = argc - 2 };
    int before;
    do {        // again, while the format takes arguments and some are left
        before = p.i;
        for (const char *s = argv[1]; s && *s && !p.stop;) {
            if (*s == '\\') s += 1 + pf_escape(&p, s + 1, 0);
            else if (*s == '%' && s[1] == '%') { add(&p.o, "%", 1); s += 2; }
            else if (*s == '%') { s = pf_convert(&p, s + 1); if (!s) p.stop = 1; }
            else add(&p.o, s++, 1);
        }
    } while (!p.stop && p.i < p.n && p.i > before);
    int rc = print(sh, "printf", &p.o);
    return rc ? rc : p.rc;
}

// --- read -------------------------------------------------------------------------

// Cuts the line for `read`: IFS's rules, but the last name takes what is
// left whole. `keep[i]`: a backslash covered it, so it separates nothing.
struct cut { const char *s, *keep, *ifs; size_t n, i; };

static int cut_sep(const struct cut *c, size_t i) {
    return i < c->n && !c->keep[i] && c->s[i] && strchr(c->ifs, c->s[i]) != 0;
}
static int cut_blank(const struct cut *c, size_t i) {
    return cut_sep(c, i) && (c->s[i] == ' ' || c->s[i] == '\t' || c->s[i] == '\n');
}

// Past the separator at c->i: blanks, one other, blanks.
static void cut_skip(struct cut *c) {
    while (cut_blank(c, c->i)) c->i++;
    if (cut_sep(c, c->i)) c->i++;
    while (cut_blank(c, c->i)) c->i++;
}

static char *cut_next(struct cut *c, int last) {
    size_t from = c->i;
    while (c->i < c->n && !cut_sep(c, c->i)) c->i++;
    size_t to = c->i;
    cut_skip(c);
    if (last && c->i < c->n) {      // more than one field: all of it, less blanks
        to = c->n;
        while (to > from && cut_blank(c, to - 1)) to--;
    }
    return tosh_dup_n(c->s + from, to - from);
}

int tosh_bi_read(struct tosh *sh, char **argv, int argc) {
    int raw = 0, i = 1;
    const char *prompt = 0;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (strcmp(argv[i], "--") == 0) { i++; break; }
        if (strcmp(argv[i], "-r") == 0) raw = 1;
        else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) prompt = argv[++i];
        else { tosh_complain(sh, "read", argv[i], ": no such option"); return TOSH_ST_SYNTAX; }
    }
    for (int k = i; k < argc; k++)
        if (!tosh_valid_name(argv[k], (int)strlen(argv[k]))) {
            tosh_complain(sh, "read", "`", argv[k], "': not a valid name");
            return TOSH_ST_SYNTAX;
        }
    if (sh->io[0] < 0) return tosh_complain(sh, "read", "fd 0 is closed");
    if (prompt && isatty(sh->io[0])) tosh_put(sh, 2, prompt, strlen(prompt));

    // **A BYTE AT A TIME**: what follows the line is for whoever reads next
    // -- the rest of `while read x; do cat; done < file`.
    struct bytes line = { 0 }, keep = { 0 };
    int code = 0, covered = 0;
    for (;;) {
        char c;
        ssize_t n = read(sh->io[0], &c, 1);
        if (n < 0 && errno == EINTR) {
            tosh_poll(sh);
            if (!tosh_stopping(sh)) continue;
            free(line.b);
            free(keep.b);
            return sh->last_status;
        }
        if (n <= 0) { code = 1; break; }     // no newline: what there was is still set
        if (!c) continue;
        if (covered) {
            covered = 0;
            if (c == '\n') continue;         // the line goes on
            add(&line, &c, 1);
            add(&keep, "\1", 1);
            continue;
        }
        if (c == '\\' && !raw) { covered = 1; continue; }
        if (c == '\n') break;
        add(&line, &c, 1);
        add(&keep, "\0", 1);
    }
    if (line.oom || keep.oom) code = tosh_complain(sh, "read", "out of memory");

    const char *ifs = tosh_var_get(sh, "IFS");
    struct cut c = { line.b, keep.b, ifs ? ifs : " \t\n", line.n, 0 };
    char *reply = "REPLY";
    char **names = i < argc ? argv + i : &reply;
    int nname = i < argc ? argc - i : 1;
    if (i < argc) while (cut_blank(&c, c.i)) c.i++;
    for (int k = 0; k < nname && !line.oom && !keep.oom; k++) {
        // Alone in $REPLY the line is as it came (bash's).
        char *v = i < argc ? cut_next(&c, k == nname - 1) : tosh_dup_n(line.b ? line.b : "", line.n);
        if (!v || !tosh_var_set(sh, names[k], v, 0)) code = TOSH_ST_SYNTAX;
        free(v);
    }
    free(line.b);
    free(keep.b);
    return code;
}

// --- getopts --------------------------------------------------------------------------

static int set_optind(struct tosh *sh, int v, int at) {
    char b[16];
    snprintf(b, sizeof b, "%d", v);
    int ok = tosh_var_set(sh, "OPTIND", b, 0);
    sh->opt_at = at;          // setting OPTIND starts over; this does not
    return ok;
}

int tosh_bi_getopts(struct tosh *sh, char **argv, int argc) {
    if (argc < 3 || !tosh_valid_name(argv[2], (int)strlen(argv[2]))) {
        tosh_complain(sh, "getopts", "usage: getopts OPTIONS NAME [ARGUMENT...]");
        return TOSH_ST_SYNTAX;
    }
    char **args = argc > 3 ? argv + 3 : sh->params;
    int nargs = argc > 3 ? argc - 3 : sh->nparam;
    const char *opts = argv[1], *name = argv[2], *v = tosh_var_get(sh, "OPTIND");
    int quiet = *opts == ':', ind = v ? atoi(v) : 1;
    if (ind < 1) ind = 1;
    const char *arg = ind <= nargs ? args[ind - 1] : 0;
    int at = sh->opt_at;
    if (at && (!arg || (int)strlen(arg) <= at)) at = 0;
    if (!at) {
        int end = arg && strcmp(arg, "--") == 0;
        if (!arg || arg[0] != '-' || !arg[1] || end) {
            tosh_var_unset(sh, "OPTARG");
            set_optind(sh, ind + end, 0);
            tosh_var_set(sh, name, "?", 0);
            return 1;
        }
        at = 1;
    }
    char opt[2] = { arg[at++], 0 };
    const char *known = opt[0] == ':' ? 0 : strchr(opts + quiet, opt[0]);
    const char *value = 0, *answer = opt;
    int more = arg[at] != '\0';
    if (!known) {
        if (!quiet) tosh_say(sh, "no such option: -", opt);
        else value = opt;
        answer = "?";
    } else if (known[1] == ':') {
        if (more) value = arg + at;
        else if (ind < nargs) value = args[ind++];
        else {
            if (!quiet) tosh_say(sh, "option -", opt, " needs an argument");
            else value = opt;
            answer = quiet ? ":" : "?";
        }
        more = 0;
    }
    int ok = value ? tosh_var_set(sh, "OPTARG", value, 0) : tosh_var_unset(sh, "OPTARG");
    ok = ok && set_optind(sh, more ? ind : ind + 1, more ? at : 0);
    return ok && tosh_var_set(sh, name, answer, 0) ? 0 : TOSH_ST_SYNTAX;
}

// --- ulimit -----------------------------------------------------------------------------

static const struct { char letter; int what; unsigned unit; const char *name; } LIMITS[] = {
    { 'c', RLIMIT_CORE, 512, "core file (blocks)" },   { 'd', RLIMIT_DATA, 1024, "data (KiB)" },
    { 'f', RLIMIT_FSIZE, 512, "file size (blocks)" },  { 'n', RLIMIT_NOFILE, 1, "open files" },
    { 's', RLIMIT_STACK, 1024, "stack (KiB)" },        { 't', RLIMIT_CPU, 1, "processor time (s)" },
    { 'v', RLIMIT_AS, 1024, "memory (KiB)" },
};
#define NLIMITS (int)(sizeof LIMITS / sizeof LIMITS[0])

int tosh_bi_ulimit(struct tosh *sh, char **argv, int argc) {
    int which = 2, all = 0, hard = 0, soft = 0, i = 1;    // -f when none is named
    for (; i < argc && argv[i][0] == '-'; i++)
        for (const char *c = argv[i] + 1; *c; c++) {
            int k = 0;
            while (k < NLIMITS && LIMITS[k].letter != *c) k++;
            if (*c == 'a') all = 1;
            else if (*c == 'H') hard = 1;
            else if (*c == 'S') soft = 1;
            else if (k < NLIMITS) which = k;
            else { tosh_complain(sh, "ulimit", argv[i], ": no such option"); return TOSH_ST_SYNTAX; }
        }
    struct rlimit r;
    if (i < argc && !all) {
        char *end;
        rlim_t v = strcmp(argv[i], "unlimited") == 0 ? RLIM_INFINITY : (rlim_t)strtoull(argv[i], &end, 10) * LIMITS[which].unit;
        if (v != RLIM_INFINITY && (end == argv[i] || *end))
            return tosh_complain(sh, "ulimit", argv[i], ": expected a number, or unlimited");
        if (getrlimit(LIMITS[which].what, &r) != 0) return tosh_complain(sh, "ulimit", strerror(errno));
        if (hard || !soft) r.rlim_max = v;
        if (soft || !hard) r.rlim_cur = v;
        return setrlimit(LIMITS[which].what, &r) == 0 ? 0 : tosh_complain(sh, "ulimit", strerror(errno));
    }
    for (int k = 0; k < NLIMITS; k++) {
        if ((!all && k != which) || getrlimit(LIMITS[k].what, &r) != 0) continue;
        rlim_t v = hard ? r.rlim_max : r.rlim_cur;
        char b[96], num[24] = "unlimited";
        if (v != RLIM_INFINITY) snprintf(num, sizeof num, "%llu", (unsigned long long)(v / LIMITS[k].unit));
        if (all) snprintf(b, sizeof b, "%-20s -%c  %s\n", LIMITS[k].name, LIMITS[k].letter, num);
        else snprintf(b, sizeof b, "%s\n", num);
        tosh_emit(sh, b);
    }
    return 0;
}
