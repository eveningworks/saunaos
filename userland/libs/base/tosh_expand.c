// tosh's expansion: a word as typed into the arguments its command gets,
// just before that command runs -- so `false; echo $?` sees the 1.
//
// WHERE EACH BYTE CAME FROM decides what happens to it next (X_*): only
// an unquoted expansion is split at IFS, and only an unquoted byte --
// typed or expanded -- can be a pattern character. So a word is first
// filled into a buffer that remembers, then cut into fields, then
// matched against file names: POSIX's order.
//
// The reader has already found where each `$( )`, `${ }` and `$(( ))`
// ends (struct tosh_span), so nothing here can run off a word.
#include "base/tosh_internal.h"
#include "knum.h"     // k_itoa()
#include <errno.h>
#include <fnmatch.h>
#include <glob.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int tosh_argv_push(struct tosh_argv *a, char *s) {
    if (a->n + 1 >= a->cap) {
        int nc = a->cap ? a->cap * 2 : 8;
        char **v = realloc(a->v, (size_t)nc * sizeof *v);
        if (!v) { free(s); return 0; }
        a->v = v;
        a->cap = nc;
    }
    a->v[a->n++] = s;
    a->v[a->n] = 0;
    return 1;
}

void tosh_argv_free(struct tosh_argv *a) {
    for (int i = 0; i < a->n; i++) free(a->v[i]);
    free(a->v);
    a->v = 0;
    a->n = a->cap = 0;
}

enum {
    X_LIT, X_QUOTED, X_EXP,
    X_BREAK,   // between two of "$@"'s: a field ends here whatever IFS says
};

struct xbuf {
    char *b;
    unsigned char *m;
    int n, cap;
    int *quotes;   // where a quote opened: a `""` there still makes a field
    int nq, qcap;
    int no_params; // a "$@" with nothing in it, which is no field
    int oom;
};

struct fill {              // what does not change while a word is filled
    struct tosh *sh;
    const struct tosh_word *w;
    struct xbuf *x;
    int assign;            // a `~` counts after a `:` too
};

static void xput(struct xbuf *x, char c, unsigned char mask) {
    if (x->oom) return;
    if (x->n + 1 >= x->cap) {
        int nc = x->cap ? x->cap * 2 : 64;
        char *b = realloc(x->b, (size_t)nc);
        if (!b) { x->oom = 1; return; }
        x->b = b;
        unsigned char *m = realloc(x->m, (size_t)nc);
        if (!m) { x->oom = 1; return; }
        x->m = m;
        x->cap = nc;
    }
    x->b[x->n] = c;
    x->m[x->n] = mask;
    x->n++;
}

static void xputs(struct xbuf *x, const char *s, unsigned char mask) {
    while (s && *s) xput(x, *s++, mask);
}

static void xquote(struct xbuf *x) {
    if (x->oom) return;
    if (x->nq == x->qcap) {
        int nc = x->qcap ? x->qcap * 2 : 4;
        int *q = realloc(x->quotes, (size_t)nc * sizeof *q);
        if (!q) { x->oom = 1; return; }
        x->quotes = q;
        x->qcap = nc;
    }
    x->quotes[x->nq++] = x->n;
}

static void xfree(struct xbuf *x) {
    free(x->b);
    free(x->m);
    free(x->quotes);
}

static const char *ifs_of(struct tosh *sh) {
    const char *v = tosh_var_get(sh, "IFS");
    return v ? v : " \t\n";
}

// The buffer as one string. A PATTERN has what was quoted escaped, so
// `"*".c` matches only `*.c`.
static char *xstring(struct tosh *sh, const struct xbuf *x, int pattern) {
    char *d = x->oom ? 0 : malloc((size_t)x->n * 2 + 1);
    if (!d) { tosh_say(sh, "out of memory expanding a word"); return 0; }
    char sep = *ifs_of(sh);
    int n = 0;
    for (int k = 0; k < x->n; k++) {
        char c = x->b[k];
        if (x->m[k] == X_BREAK) { if (sep) d[n++] = sep; continue; }
        if (pattern && x->m[k] == X_QUOTED && strchr("*?[]\\-!^", c)) d[n++] = '\\';
        d[n++] = c;
    }
    d[n] = '\0';
    return d;
}

static const struct tosh_span *span_at(const struct tosh_word *w, int at) {
    const struct tosh_span *s = w->spans;
    while (s && s->at < at) s = s->next;
    return s && s->at == at ? s : 0;
}

// Where a double quote's text is, for the characters that differ there.
enum { IN_HERE = 1, IN_BRACE = 2 };   // `"` is a character; `\}` is a `}`
static int fill(const struct fill *f, int i, int end, int dq, int in, unsigned char lit);

// --- parameters ---------------------------------------------------------------

// The value of a parameter named by `n` bytes at `s`; NULL when it is
// not set. `num` is where a number goes.
static const char *param(struct tosh *sh, const char *s, int n, char num[24]) {
    long v;
    if (n == 1) switch (*s) {
    case '?': v = sh->last_status; goto number;
    case '$': v = sh->shell_pid; goto number;
    case '#': v = sh->nparam; goto number;
    case '!': if (sh->last_bg_pid <= 0) return 0; v = sh->last_bg_pid; goto number;
    case '-': {
        int at = 0;
        for (const struct tosh_option *o = tosh_options; o->letter && at < 20; o++)
            if (sh->opts & o->bit) num[at++] = o->letter;
        if (!sh->script) num[at++] = 'i';
        num[at] = '\0';
        return num;
    }
    case '0': return sh->name ? sh->name : "tosh";
    }
    if (*s >= '0' && *s <= '9') {
        long k = 0;
        for (int i = 0; i < n && k < 1000000000; i++) k = k * 10 + (s[i] - '0');
        return k >= 1 && k <= sh->nparam ? sh->params[k - 1] : 0;
    }
    char *name = tosh_dup_n(s, (size_t)n);
    if (!name) return 0;
    const char *r = tosh_var_get(sh, name);
    free(name);
    return r;
number:
    k_itoa(v, num, 24);
    return num;
}

// `$@` and `$*`. In quotes "$@" is one field per parameter and "$*" is
// one, joined by IFS's first character; unquoted, both are a field each.
static void params(struct tosh *sh, struct xbuf *x, char which, unsigned char mask) {
    char sep = *ifs_of(sh);
    int join = which == '*' && mask == X_QUOTED;
    if (!sh->nparam && which == '@') x->no_params = 1;
    for (int i = 0; i < sh->nparam; i++) {
        if (i && join) { if (sep) xput(x, sep, X_QUOTED); }
        else if (i) {
            xput(x, ' ', X_BREAK);
            if (mask == X_QUOTED) xquote(x);
        }
        xputs(x, sh->params[i], mask);
    }
}

// The bytes `pat` matches at the front or the back of `v`: the fewest,
// or the most. -1 for none.
static int trim(char *v, const char *pat, int front, int most) {
    int n = (int)strlen(v);
    for (int k = 0; k <= n; k++) {
        int len = most ? n - k : k;
        int hit;
        if (front) {
            char c = v[len];
            v[len] = '\0';
            hit = fnmatch(pat, v, 0) == 0;
            v[len] = c;
        } else {
            hit = fnmatch(pat, v + n - len, 0) == 0;
        }
        if (hit) return len;
    }
    return -1;
}

static int bad_subst(const struct fill *f, int at, int end) {
    char *t = tosh_dup_n(f->w->text + at, (size_t)(end - at));
    tosh_say(f->sh, t ? t : "", ": bad substitution");
    free(t);
    return -1;
}

static int unset_error(struct tosh *sh, const char *name, int n) {
    char *t = tosh_dup_n(name, (size_t)n);
    tosh_say(sh, t ? t : "", ": parameter not set");
    free(t);
    return -1;
}

// ${NAME op word}, the `$` at `at` and past the `}` at `end`.
static int brace(const struct fill *f, int at, int end, int dq) {
    struct tosh *sh = f->sh;
    const char *t = f->w->text;
    unsigned char mask = dq ? X_QUOTED : X_EXP;
    int i = at + 2, last = end - 1;      // last: at the `}`
    int length = 0;
    if (t[i] == '#' && i + 1 < last) {   // ${#x}; `${#}` is $#, `${#-w}` an operator on it
        char c = t[i + 1];
        if (!strchr("-=?+:%#", c) || (i + 2 == last && c != ':' && c != '%' && c != '=' && c != '+')) {
            length = 1;
            i++;
        }
    }
    int name = i, n = 0;
    if (t[i] >= '0' && t[i] <= '9') while (t[i + n] >= '0' && t[i + n] <= '9') n++;
    else if (tosh_valid_name(t + i, 1)) while (i + n < last && tosh_valid_name(t + i, n + 1)) n++;
    else if (i < last && strchr("@*#?-$!", t[i])) n = 1;
    if (!n) return bad_subst(f, at, end);
    i += n;
    char num[24];
    int all = n == 1 && (t[name] == '@' || t[name] == '*');
    const char *v = all ? (sh->nparam ? "x" : 0) : param(sh, t + name, n, num);

    if (length) {
        if (i != last) return bad_subst(f, at, end);
        if (!v && !all && (sh->opts & TOSH_O_NOUNSET)) return unset_error(sh, t + name, n);
        long chars = 0;    // characters, as POSIX and fnmatch()'s `?` count
        if (all) chars = sh->nparam;
        else for (const char *p = v; p && *p; p++) chars += ((unsigned char)*p & 0xc0) != 0x80;
        k_itoa(chars, num, sizeof num);
        xputs(f->x, num, mask);
        return 0;
    }

    int colon = i < last && t[i] == ':';
    if (colon) i++;
    char op = i < last ? t[i] : 0;
    if (!op && !colon) {
        if (all) params(sh, f->x, t[name], mask);
        else if (v) xputs(f->x, v, mask);
        else if (sh->opts & TOSH_O_NOUNSET) return unset_error(sh, t + name, n);
        return 0;
    }
    if (!op || !strchr(colon ? "-=?+" : "-=?+%#", op)) return bad_subst(f, at, end);
    i++;

    if (op == '%' || op == '#') {
        int most = i < last && t[i] == op;
        if (most) i++;
        if (!v || all) {
            if (all) return bad_subst(f, at, end);
            return sh->opts & TOSH_O_NOUNSET ? unset_error(sh, t + name, n) : 0;
        }
        // Copied: what the pattern expands may set the variable.
        char *val = strdup(v);
        struct xbuf px = { 0 };
        struct fill pf = { sh, f->w, &px, 0 };
        char *pat = 0;
        int rc = -1;
        if (fill(&pf, i, last, 0, 0, X_LIT) == 0 && (pat = xstring(sh, &px, 1)) && val) {
            int cut = trim(val, pat, op == '#', most);
            if (cut > 0 && op == '%') val[strlen(val) - (size_t)cut] = '\0';
            xputs(f->x, val + (cut > 0 && op == '#' ? cut : 0), mask);
            rc = 0;
        }
        free(pat);
        free(val);
        xfree(&px);
        return rc;
    }

    int set = v && (!colon || *v || (all && sh->nparam));
    if (op == '+') return set ? fill(f, i, last, dq, IN_BRACE, mask) : 0;
    if (set) {
        if (all) params(sh, f->x, t[name], mask); else xputs(f->x, v, mask);
        return 0;
    }
    if (op == '-') return fill(f, i, last, dq, IN_BRACE, mask);

    // `=` and `?` want the word as a string first.
    struct xbuf wx = { 0 };
    struct fill wf = { sh, f->w, &wx, 0 };
    char *word = fill(&wf, i, last, dq, IN_BRACE, X_LIT) == 0 ? xstring(sh, &wx, 0) : 0;
    xfree(&wx);
    if (!word) return -1;
    char *nm = tosh_dup_n(t + name, (size_t)n);
    int rc = -1;
    if (!nm) {
        tosh_say(sh, "out of memory");
    } else if (op == '?') {
        tosh_say(sh, nm, ": ", *word ? word : colon ? "parameter not set or empty" : "parameter not set");
    } else if (!tosh_valid_name(nm, n)) {
        rc = bad_subst(f, at, end);
    } else if (tosh_var_set(sh, nm, word, 0)) {
        xputs(f->x, word, mask);
        rc = 0;
    }
    free(nm);
    free(word);
    return rc;
}

// --- the rest of what a `$` can be ---------------------------------------------

// `$(cmd)`: what cmd prints, less the newlines it ends with.
static int command(const struct fill *f, const struct tosh_span *s, unsigned char mask) {
    struct tosh *sh = f->sh;
    char *text = 0;
    size_t n = 0;
    int status = s->list ? tosh_capture(sh, s->list, &text, &n) : 0;
    if (status < 0) return -1;
    while (n && text[n - 1] == '\n') n--;
    for (size_t i = 0; i < n; i++) if (text[i]) xput(f->x, text[i], mask);
    free(text);
    sh->subst_status = status;
    return sh->unwind == TOSH_U_LINE ? -1 : 0;   // Ctrl-C ends the whole line
}

static int arith(const struct fill *f, int at, int end, unsigned char mask) {
    struct xbuf ax = { 0 };
    struct fill af = { f->sh, f->w, &ax, 0 };
    char *expr = 0, num[24];
    intmax_t v;
    int rc = -1;
    if (fill(&af, at + 3, end - 2, 1, IN_HERE, X_QUOTED) == 0 && (expr = xstring(f->sh, &ax, 0)) &&
        tosh_arith(f->sh, expr, &v)) {
        k_itoa((long)v, num, sizeof num);
        xputs(f->x, num, mask);
        rc = 0;
    }
    free(expr);
    xfree(&ax);
    return rc;
}

static int dollar(const struct fill *f, int *i, int dq, unsigned char mask) {
    struct tosh *sh = f->sh;
    const char *t = f->w->text;
    int at = *i;
    const struct tosh_span *s = span_at(f->w, at);
    if (s) {
        *i = s->end;
        if (s->cmd) return command(f, s, mask);
        return t[at + 1] == '{' ? brace(f, at, s->end, dq) : arith(f, at, s->end, mask);
    }
    const char *p = t + at + 1;
    int n = 0;
    if (*p == '@' || *p == '*') { params(sh, f->x, *p, mask); *i += 2; return 0; }
    if ((*p >= '0' && *p <= '9') || (*p && strchr("?$#!-", *p))) n = 1;
    else while (tosh_valid_name(p, n + 1)) n++;
    if (!n) { xput(f->x, '$', dq ? X_QUOTED : X_LIT); *i += 1; return 0; }
    *i += 1 + n;
    char num[24];
    const char *v = param(sh, p, n, num);
    if (!v && (sh->opts & TOSH_O_NOUNSET)) return unset_error(sh, p, n);
    xputs(f->x, v, mask);
    return 0;
}

// `~` or `~name` up to a `/` (or a `:`, in an assignment): the bytes it
// took, 0 when it is only a character.
static int tilde(const struct fill *f, int i, int end) {
    const char *t = f->w->text + i;
    int n = 1;
    while (i + n < end && t[n] != '/' && !(f->assign && t[n] == ':')) {
        if (strchr("'\"\\$`", t[n])) return 0;
        n++;
    }
    const char *home = 0;
    if (n == 1) {
        home = tosh_var_get(f->sh, "HOME");
    } else {
        char *name = tosh_dup_n(t + 1, (size_t)n - 1);
        const struct passwd *pw = name ? getpwnam(name) : 0;
        free(name);
        home = pw ? pw->pw_dir : 0;
    }
    if (!home) return 0;
    xputs(f->x, home, X_QUOTED);    // not split or globbed, as in bash
    return n;
}

// text[i, end) into f->x. `dq`: inside double quotes, `in` saying which
// kind (IN_*). `lit`: what a plain character counts as.
static int fill(const struct fill *f, int i, int end, int dq, int in, unsigned char lit) {
    const char *t = f->w->text;
    struct xbuf *x = f->x;
    int start = i;
    while (i < end) {
        char c = t[i];
        if (c == '\\' && i + 1 < end) {
            if (dq && !strchr("\\$`", t[i + 1]) && (t[i + 1] != '"' || (in & IN_HERE)) &&
                (t[i + 1] != '}' || !(in & IN_BRACE))) {
                xput(x, c, X_QUOTED);
                i++;
                continue;
            }
            if (!dq) xquote(x);
            xput(x, t[i + 1], X_QUOTED);
            i += 2;
        } else if (c == '\'' && !dq) {
            xquote(x);
            for (i++; i < end && t[i] != '\''; i++) xput(x, t[i], X_QUOTED);
            i++;
        } else if (c == '"' && !(in & IN_HERE)) {
            int e = i + 1;       // the closing one, past whatever is inside
            while (e < end && t[e] != '"') {
                const struct tosh_span *s = span_at(f->w, e);
                e = s ? s->end : t[e] == '\\' ? e + 2 : e + 1;
            }
            int n = x->n, nq = x->nq;
            x->no_params = 0;
            xquote(x);
            if (fill(f, i + 1, e, 1, 0, X_QUOTED) < 0) return -1;
            if (x->no_params && x->n == n && x->nq == nq + 1) x->nq = nq;
            x->no_params = 0;
            i = e + 1;
        } else if (c == '$') {
            if (dollar(f, &i, dq, dq ? X_QUOTED : X_EXP) < 0) return -1;
        } else if (c == '`') {
            const struct tosh_span *s = span_at(f->w, i);
            if (!s) { xput(x, c, lit); i++; continue; }
            i = s->end;
            if (command(f, s, dq ? X_QUOTED : X_EXP) < 0) return -1;
        } else {
            int n = 0;
            if (c == '~' && !dq && (i == start || (f->assign && t[i - 1] == ':')))
                n = tilde(f, i, end);
            if (!n) { xput(x, c, lit); n = 1; }
            i += n;
        }
    }
    return 0;
}

// --- fields ----------------------------------------------------------------------

// One field [s, e) of x: globbed when it has an unquoted `*`, `?` or
// `[ ]`, else kept as it is. NO MATCH KEEPS THE WORD, as POSIX and bash
// have it (zsh and fish refuse the line).
static int field(struct tosh *sh, struct xbuf *x, int s, int e, struct tosh_argv *out) {
    int magic = 0, open = 0;     // a `[` is one only with its `]`: `[ -f x ]` reads no folder
    for (int k = s; k < e; k++) {
        if (x->m[k] == X_QUOTED) continue;
        if (x->b[k] == '*' || x->b[k] == '?' || (x->b[k] == ']' && open)) magic = 1;
        if (x->b[k] == '[') open = 1;
    }
    if (magic && !(sh->opts & TOSH_O_NOGLOB)) {
        char *pat = malloc((size_t)(e - s) * 2 + 1);
        if (!pat) return 0;
        int n = 0;
        for (int k = s; k < e; k++) {
            char c = x->b[k];
            if (c == '\\' || (x->m[k] == X_QUOTED && strchr("*?[]", c))) pat[n++] = '\\';
            pat[n++] = c;
        }
        pat[n] = '\0';
        glob_t g = { 0 };
        int r = glob(pat, 0, 0, &g);
        free(pat);
        if (r == 0) {
            for (size_t k = 0; k < g.gl_pathc; k++) {
                char *d = strdup(g.gl_pathv[k]);
                if (!d || !tosh_argv_push(out, d)) { globfree(&g); return 0; }
            }
            globfree(&g);
            return 1;
        }
        globfree(&g);   // nothing on a failure, but globfree() says so, not us
        if (r == GLOB_NOSPACE) return 0;
    }
    char *d = tosh_dup_n(x->b + s, (size_t)(e - s));
    return d && tosh_argv_push(out, d);
}

static int is_white(char c) { return c == ' ' || c == '\t' || c == '\n'; }

// Cuts x into fields. White space in IFS separates in runs and gives no
// empty field; any other character of IFS ends one field each time.
static int split(struct tosh *sh, struct xbuf *x, struct tosh_argv *out) {
    const char *ifs = ifs_of(sh);
    int s = 0, q = 0, k = 0;
    #define SEP(i) ((i) < x->n && x->m[i] == X_EXP && x->b[i] && strchr(ifs, x->b[i]))
    for (;;) {
        int end = k >= x->n, brk = !end && x->m[k] == X_BREAK;
        if (!end && !brk && !SEP(k)) { k++; continue; }
        int have = k > s;
        while (q < x->nq && x->quotes[q] <= k) { if (x->quotes[q] >= s) have = 1; q++; }
        int hard = !end && !brk && !is_white(x->b[k]);
        if ((have || hard) && !field(sh, x, s, k, out)) return 0;
        if (end) return 1;
        k++;
        if (!brk) {
            while (SEP(k) && is_white(x->b[k])) k++;
            // `a : b`: the `:` belongs to the space that ended `a`.
            if (!hard && have && SEP(k)) { k++; while (SEP(k) && is_white(x->b[k])) k++; }
        }
        s = k;
    }
    #undef SEP
}

int tosh_expand(struct tosh *sh, const struct tosh_word *w, int mode, struct tosh_argv *out) {
    if (w->plain) {
        char *same = strdup(w->text);
        if (same && tosh_argv_push(out, same)) return 0;
        tosh_say(sh, "out of memory expanding a word");
        return -1;
    }
    if (mode != TOSH_X_FIELDS) {
        char *one = tosh_expand_one(sh, w, 0, mode);
        if (!one) return -1;
        if (tosh_argv_push(out, one)) return 0;
        tosh_say(sh, "out of memory expanding a word");
        return -1;
    }
    struct xbuf x = { 0 };
    struct fill f = { sh, w, &x, 0 };
    int rc = fill(&f, 0, w->len, 0, 0, X_LIT);
    if (rc == 0 && (x.oom || !split(sh, &x, out))) {
        tosh_say(sh, "out of memory expanding a word");
        rc = -1;
    }
    xfree(&x);
    return rc;
}

char *tosh_expand_one(struct tosh *sh, const struct tosh_word *w, int from, int mode) {
    // Not a pattern: `[a-` in one means something to fnmatch().
    if (w->plain && mode != TOSH_X_PATTERN) {
        char *same = strdup(w->text + from);
        if (!same) tosh_say(sh, "out of memory expanding a word");
        return same;
    }
    struct xbuf x = { 0 };
    struct fill f = { sh, w, &x, mode == TOSH_X_ASSIGN };
    int here = mode == TOSH_X_HERE;
    char *one = 0;
    if (fill(&f, from, w->len, here, here ? IN_HERE : 0, here ? X_QUOTED : X_LIT) == 0)
        one = xstring(sh, &x, mode == TOSH_X_PATTERN);
    xfree(&x);
    return one;
}
