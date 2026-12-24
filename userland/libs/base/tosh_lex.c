// tosh's reader: a line into tokens, aliases replaced as they are read,
// and each word expanded when its command runs. tosh.c runs the result.
//
// TWO PASSES, AT TWO TIMES, as in every POSIX shell. The LEXER decides
// where words end and which operators are there, and checks the quoting;
// it expands nothing. EXPANSION happens per pipeline, just before it
// runs -- so `cd /tmp; ls *` globs in /tmp, and `false; echo $?` sees
// the 1. Aliases are the exception: POSIX replaces them while reading,
// so one defined on a line takes effect from the next line, as in bash.
//
// **A QUOTED ARGUMENT REACHES THE PROGRAM WHOLE ONLY BECAUSE THE SPAWN
// CARRIES A VECTOR** (SPAWN_ARGV, abi/syscall_abi.h). The string form
// would split it again at the kernel.
#include "base/tosh_internal.h"
#include "rt/sys.h"
#include "knum.h"     // k_itoa() -- $?, $$, $!
#include <glob.h>
#include <stdlib.h>
#include <string.h>

// --- tokens -------------------------------------------------------------

static int push_tok(struct tosh *sh, int kind, const char *raw, int len) {
    if (sh->ntok == sh->tokcap) {
        int nc = sh->tokcap ? sh->tokcap * 2 : 16;
        struct tosh_tok *t = realloc(sh->toks, (size_t)nc * sizeof *t);
        if (!t) return 0;
        sh->toks = t;
        sh->tokcap = nc;
    }
    char *copy = 0;
    if (raw) {
        copy = malloc((size_t)len + 1);
        if (!copy) return 0;
        memcpy(copy, raw, (size_t)len);
        copy[len] = '\0';
    }
    sh->toks[sh->ntok].raw = copy;
    sh->toks[sh->ntok].kind = (unsigned char)kind;
    sh->toks[sh->ntok].fd = 0;
    sh->toks[sh->ntok].via = 0;
    sh->ntok++;
    return 1;
}

void tosh_toks_free(struct tosh *sh) {
    for (int i = 0; i < sh->ntok; i++) { free(sh->toks[i].raw); free(sh->toks[i].via); }
    sh->ntok = 0;
}

static int is_blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// The operator at `p` and its length, or 0 for none.
static int op_at(const char *p, int *kind) {
    switch (p[0]) {
    case '|': *kind = p[1] == '|' ? T_OR : T_PIPE;    return p[1] == '|' ? 2 : 1;
    case '&': *kind = p[1] == '&' ? T_AND : T_AMP;    return p[1] == '&' ? 2 : 1;
    case ';': *kind = T_SEMI;                          return 1;
    case '(': *kind = T_LPAREN;                        return 1;
    case ')': *kind = T_RPAREN;                        return 1;
    case '<': *kind = p[1] == '&' ? T_DUP : T_IN;      return p[1] == '&' ? 2 : 1;
    case '>': if (p[1] == '&') { *kind = T_DUP;        return 2; }
              *kind = p[1] == '>' ? T_APPEND : T_OUT;  return p[1] == '>' ? 2 : 1;
    default:  return 0;
    }
}

// Past the `"` closing the one before `p`, and past the `)` closing the
// `(` at `p`; NULL when the line ends first. Quotes and nesting count, so
// the `)` in `$(echo ")")` closes nothing.
static const char *skip_subst(const char *p);

static const char *skip_dquote(const char *p) {
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) p += 2;
        else if (*p == '$' && p[1] == '(') { p = skip_subst(p + 1); if (!p) return 0; }
        else p++;
    }
    return *p ? p + 1 : 0;
}

static const char *skip_subst(const char *p) {
    int depth = 0;
    while (*p) {
        char c = *p++;
        if (c == '\\' && *p) p++;
        else if (c == '\'') { p = strchr(p, '\''); if (!p) return 0; p++; }
        else if (c == '"') { p = skip_dquote(p); if (!p) return 0; }
        else if (c == '(') depth++;
        else if (c == ')' && --depth == 0) return p;
    }
    return 0;
}

static char *dup_range(const char *s, int n) {
    char *d = malloc((size_t)n + 1);
    if (!d) return 0;
    memcpy(d, s, (size_t)n);
    d[n] = '\0';
    return d;
}

// The aliases being replaced right now, innermost first: one is never
// replaced inside its own value, which is what stops `alias ls='ls -F'`
// recursing (POSIX).
struct active { const char *name; int len; const struct active *up; };

static int is_active(const struct active *a, const char *w, int len) {
    for (; a; a = a->up)
        if (a->len == len && memcmp(a->name, w, (size_t)len) == 0) return 1;
    return 0;
}

static int lex_into(struct tosh *sh, const char *in, const struct active *act,
                    int *cmdpos);

// A word, with the aliases it came through where it has a `$( )`: its line
// is read again when it runs, and must not replace them then either --
// `alias date='echo $(date)'` would fork for ever.
static int push_word(struct tosh *sh, const char *raw, int len, const struct active *act) {
    if (!push_tok(sh, T_WORD, raw, len)) return 0;
    struct tosh_tok *t = &sh->toks[sh->ntok - 1];
    if (!act || !strstr(t->raw, "$(")) return 1;
    size_t n = 1;
    for (const struct active *a = act; a; a = a->up) n += (size_t)a->len + 1;
    char *v = t->via = malloc(n);
    if (!v) return 0;
    for (const struct active *a = act; a; a = a->up) {
        memcpy(v, a->name, (size_t)a->len);
        v += a->len;
        *v++ = ' ';
    }
    *v = '\0';
    return 1;
}

// The `$(` at *in: steps past its `)`, having checked the line inside.
// CHECKED NOW, with the rest of the line: found only when it ran, a typo
// in `rm $(find | ) *.c` would leave the rm running without it.
static int lex_subst(struct tosh *sh, const char **in, const struct active *act) {
    const char *open = *in + 1;
    if (open[1] == '(') {
        tosh_err(sh, "tosh: no arithmetic, `$((`, here -- dash has it\n");
        return -1;
    }
    const char *end = skip_subst(open);
    if (!end) { tosh_err(sh, "tosh: `$(` with no `)`\n"); return -1; }
    char *line = dup_range(open + 1, (int)(end - open) - 2);
    if (!line) { tosh_err(sh, "tosh: out of memory reading the line\n"); return -1; }
    struct tosh inner = *sh;   // its aliases and sinks, tokens of its own
    inner.toks = 0;
    inner.ntok = inner.tokcap = 0;
    int cmdpos = 1;
    int bad = lex_into(&inner, line, act, &cmdpos) < 0 || tosh_check_syntax(&inner) < 0;
    tosh_toks_free(&inner);
    free(inner.toks);
    free(line);
    *in = end;
    return bad ? -1 : 0;
}

int tosh_valid_name(const char *s, int len) {
    if (len <= 0) return 0;
    for (int i = 0; i < len; i++) {
        char c = s[i];
        int ok = c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (i > 0 && c >= '0' && c <= '9');
        if (!ok) return 0;
    }
    return 1;
}

int tosh_assign_len(const char *raw) {
    const char *eq = strchr(raw, '=');
    if (!eq) return 0;
    int n = (int)(eq - raw);
    return tosh_valid_name(raw, n) ? n : 0;
}

// A word an alias may replace: nothing quoted, escaped or expanded in it.
static int plain_word(const char *w, int len) {
    for (int i = 0; i < len; i++)
        if (w[i] == '\'' || w[i] == '"' || w[i] == '\\' || w[i] == '$') return 0;
    return 1;
}

static const char *alias_n(const struct tosh *sh, const char *w, int len) {
    for (int i = 0; i < sh->nalias; i++)
        if ((int)strlen(sh->aliases[i].name) == len &&
            memcmp(sh->aliases[i].name, w, (size_t)len) == 0)
            return sh->aliases[i].value;
    return 0;
}

// Lexes `in` onto sh->toks. `*cmdpos`: the next word is a command's
// first, where an alias applies -- in on entry, out on return, so an
// alias whose value ends in a blank lets the word after it be one too.
static int lex_into(struct tosh *sh, const char *in, const struct active *act,
                    int *cmdpos) {
    int after_redir = 0;
    for (;;) {
        while (is_blank(*in)) in++;
        if (!*in || *in == '#') return 0;   // `#` starting a word: a comment
        // `2>`: digits touching a `<` or `>` name its descriptor. Not in a
        // redirection's own word: in `2>&1>f` the 1 is the `&`'s.
        int kind, digits = 0;
        while (!after_redir && in[digits] >= '0' && in[digits] <= '9') digits++;
        if (in[digits] != '<' && in[digits] != '>') digits = 0;
        if (digits > 1 || (digits && *in > '2')) {
            tosh_err(sh, "tosh: only 0, 1 and 2 can be redirected (put a space before the `>`"
                         " to pass a number)\n");
            return -1;
        }
        int n = op_at(in + digits, &kind);
        if (n) {
            int fd = digits ? *in - '0' : in[0] == '<' ? 0 : 1;
            if (!push_tok(sh, kind, 0, 0)) goto nomem;
            sh->toks[sh->ntok - 1].fd = (signed char)fd;
            in += digits + n;
            if (tosh_is_redir(kind)) after_redir = 1;
            else *cmdpos = 1;
            continue;
        }
        // One word: up to an unquoted blank or operator. Its quoting is
        // only CHECKED here; tosh_expand() removes it later.
        const char *start = in;
        while (*in && !is_blank(*in) && !op_at(in, &kind)) {
            char q = *in;
            if (q == '\\') {
                if (!in[1]) { tosh_err(sh, "tosh: nothing after the backslash\n"); return -1; }
                in += 2;
            } else if (q == '\'' || q == '"') {
                in++;
                while (*in && *in != q) {
                    if (q == '"' && *in == '$' && in[1] == '(') {
                        if (lex_subst(sh, &in, act) < 0) return -1;
                        continue;
                    }
                    if (q == '"' && *in == '\\' && in[1]) in++;
                    in++;
                }
                // Refused rather than closed for the user: the version
                // that "helps" runs a command nobody finished typing.
                if (!*in) { tosh_err(sh, "tosh: unterminated quote\n"); return -1; }
                in++;
            } else if (q == '$' && in[1] == '(') {
                if (lex_subst(sh, &in, act) < 0) return -1;
            } else if (q == '$' && in[1] == '{') {
                const char *e = strchr(in, '}');
                if (!e) { tosh_err(sh, "tosh: `${` with no `}`\n"); return -1; }
                in = e + 1;
            } else {
                in++;
            }
        }
        int len = (int)(in - start);
        if (after_redir) {   // a redirection's file: never an alias
            after_redir = 0;
            if (!push_word(sh, start, len, act)) goto nomem;
            continue;
        }
        const char *val;
        if (*cmdpos && plain_word(start, len) && !is_active(act, start, len) &&
            (val = alias_n(sh, start, len))) {
            // Copied: an `alias` later on this line may free the value
            // while it is still being read.
            size_t vl = strlen(val);
            char *v = malloc(vl + 1);
            if (!v) goto nomem;
            memcpy(v, val, vl + 1);
            struct active me = { start, len, act };
            int r = lex_into(sh, v, &me, cmdpos);
            if (vl && is_blank(v[vl - 1])) *cmdpos = 1;
            free(v);
            if (r < 0) return -1;
            continue;
        }
        if (!push_word(sh, start, len, act)) goto nomem;
        // `A=1 ll` still looks up `ll`: an assignment is not the command.
        if (!tosh_assign_len(sh->toks[sh->ntok - 1].raw)) *cmdpos = 0;
    }
nomem:
    tosh_err(sh, "tosh: out of memory reading the line\n");
    return -1;
}

int tosh_lex(struct tosh *sh, const char *line) {
    tosh_toks_free(sh);
    int cmdpos = 1;
    if (lex_into(sh, line, 0, &cmdpos) < 0) { tosh_toks_free(sh); return -1; }
    return sh->ntok;
}

// --- aliases -------------------------------------------------------------

const char *tosh_alias_get(const struct tosh *sh, const char *name) {
    return alias_n(sh, name, (int)strlen(name));
}

int tosh_alias_set(struct tosh *sh, const char *name, int nlen, const char *value) {
    char *v = malloc(strlen(value) + 1);
    if (!v) return 0;
    strcpy(v, value);
    int i = 0;
    for (; i < sh->nalias; i++) {
        int c = strncmp(sh->aliases[i].name, name, (size_t)nlen);
        if (c == 0 && sh->aliases[i].name[nlen] == '\0') {   // replace
            free(sh->aliases[i].value);
            sh->aliases[i].value = v;
            return 1;
        }
        if (c > 0 || (c == 0 && sh->aliases[i].name[nlen] != '\0')) break;
    }
    if (sh->nalias == sh->aliascap) {
        int nc = sh->aliascap ? sh->aliascap * 2 : 8;
        struct tosh_alias *a = realloc(sh->aliases, (size_t)nc * sizeof *a);
        if (!a) { free(v); return 0; }
        sh->aliases = a;
        sh->aliascap = nc;
    }
    char *n = malloc((size_t)nlen + 1);
    if (!n) { free(v); return 0; }
    memcpy(n, name, (size_t)nlen);
    n[nlen] = '\0';
    memmove(&sh->aliases[i + 1], &sh->aliases[i], (size_t)(sh->nalias - i) * sizeof *sh->aliases);
    sh->aliases[i].name = n;
    sh->aliases[i].value = v;
    sh->nalias++;
    return 1;
}

int tosh_alias_unset(struct tosh *sh, const char *name) {
    for (int i = 0; i < sh->nalias; i++) {
        if (strcmp(sh->aliases[i].name, name) != 0) continue;
        free(sh->aliases[i].name);
        free(sh->aliases[i].value);
        memmove(&sh->aliases[i], &sh->aliases[i + 1],
                (size_t)(sh->nalias - i - 1) * sizeof *sh->aliases);
        sh->nalias--;
        return 1;
    }
    return 0;
}

void tosh_alias_clear(struct tosh *sh) {
    for (int i = 0; i < sh->nalias; i++) {
        free(sh->aliases[i].name);
        free(sh->aliases[i].value);
    }
    sh->nalias = 0;
}

// --- expansion -------------------------------------------------------------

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

// WHERE EACH BYTE CAME FROM decides what happens to it next: only an
// unquoted expansion is split at blanks, and only an unquoted byte --
// typed or expanded -- can be a glob character.
enum { X_LIT, X_QUOTED, X_EXP };

struct xbuf {
    char *b;
    unsigned char *m;
    int n, cap;
    int *quotes;   // where a quote opened: a `""` there still makes a field
    int nq, qcap;
    int oom;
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

static void xnum(struct xbuf *x, long v, unsigned char mask) {
    char num[24];
    size_t n = k_itoa(v, num, sizeof num);
    for (size_t i = 0; i < n; i++) xput(x, num[i], mask);
}

// `$(cmd)`, its `(` at `open`: what cmd prints, less the newlines it
// ends with.
static int subst(struct tosh *sh, const char *open, const char *end, struct xbuf *x,
                 unsigned char mask) {
    char *line = dup_range(open + 1, (int)(end - open) - 2);
    if (!line) { x->oom = 1; return 0; }
    char *text = 0;
    size_t n = 0;
    int status = tosh_capture(sh, line, &text, &n);
    free(line);
    if (status < 0) return -1;
    while (n && text[n - 1] == '\n') n--;
    for (size_t i = 0; i < n; i++) if (text[i]) xput(x, text[i], mask);
    free(text);
    sh->subst_status = status;
    return status == TOSH_INTERRUPTED ? -1 : 0;   // Ctrl-C ends the whole line
}

// The `$` at raw[*i]: a parameter, a command's output, or a `$` standing
// for itself.
static int dollar(struct tosh *sh, const char *raw, int *i, struct xbuf *x,
                  unsigned char mask) {
    const char *p = raw + *i + 1;
    if (*p == '(') {
        const char *end = skip_subst(p);   // there: the lexer refused the line without
        if (!end) return -1;
        *i += 1 + (int)(end - p);
        return subst(sh, p, end, x, mask);
    }
    if (*p == '?') { xnum(x, sh->last_status, mask); *i += 2; return 0; }
    if (*p == '$') { xnum(x, sh->shell_pid ? sh->shell_pid : sys_getpid(), mask); *i += 2; return 0; }
    if (*p == '!') {
        if (sh->last_bg_pid > 0) xnum(x, sh->last_bg_pid, mask);
        *i += 2;
        return 0;
    }
    // No positional parameters: an interactive shell started with none.
    if (*p == '#') { xput(x, '0', mask); *i += 2; return 0; }
    if (*p == '0') { xputs(x, "tosh", mask); *i += 2; return 0; }
    if ((*p >= '1' && *p <= '9') || *p == '@' || *p == '*') { *i += 2; return 0; }
    int len = 0;
    const char *name = p;
    int skip;
    if (*p == '{') {
        name = p + 1;
        const char *e = strchr(name, '}');
        len = e ? (int)(e - name) : -1;
        if (len < 0 || !tosh_valid_name(name, len)) {
            tosh_err(sh, "tosh: bad substitution: ");
            tosh_err(sh, raw);
            tosh_err(sh, "\n");
            return -1;
        }
        skip = 1 + 1 + len + 1;
    } else {
        while (tosh_valid_name(name, len + 1)) len++;
        if (!len) { xput(x, '$', mask == X_EXP ? X_LIT : mask); *i += 1; return 0; }
        skip = 1 + len;
    }
    char *nm = malloc((size_t)len + 1);
    if (!nm) { x->oom = 1; return 0; }
    memcpy(nm, name, (size_t)len);
    nm[len] = '\0';
    xputs(x, getenv(nm), mask);   // unset: nothing
    free(nm);
    *i += skip;
    return 0;
}

static int fill(struct tosh *sh, const char *raw, struct xbuf *x) {
    int i = 0;
    // `~` alone or before a `/`: $HOME. Not split or globbed, as in bash.
    if (raw[0] == '~' && (raw[1] == '/' || raw[1] == '\0') && getenv("HOME")) {
        xputs(x, getenv("HOME"), X_QUOTED);
        i = 1;
    }
    while (raw[i]) {
        char c = raw[i];
        if (c == '\\' && raw[i + 1]) {
            xquote(x);
            xput(x, raw[i + 1], X_QUOTED);
            i += 2;
        } else if (c == '\'') {
            xquote(x);
            for (i++; raw[i] && raw[i] != '\''; i++) xput(x, raw[i], X_QUOTED);
            if (raw[i]) i++;
        } else if (c == '"') {
            xquote(x);
            for (i++; raw[i] && raw[i] != '"';) {
                if (raw[i] == '\\' && raw[i + 1] && strchr("\"\\$`", raw[i + 1])) {
                    xput(x, raw[i + 1], X_QUOTED);
                    i += 2;
                } else if (raw[i] == '$') {
                    if (dollar(sh, raw, &i, x, X_QUOTED) < 0) return -1;
                } else {
                    xput(x, raw[i++], X_QUOTED);
                }
            }
            if (raw[i]) i++;
        } else if (c == '$') {
            if (dollar(sh, raw, &i, x, X_EXP) < 0) return -1;
        } else {
            xput(x, c, X_LIT);
            i++;
        }
    }
    return 0;
}

// One field [s, e) of x: globbed when an unquoted byte in it is `*`, `?`
// or `[`, else kept as it is. NO MATCH KEEPS THE WORD, as POSIX and bash
// have it (zsh and fish refuse the line).
static int field(struct xbuf *x, int s, int e, struct tosh_argv *out) {
    int magic = 0;
    for (int k = s; k < e; k++)
        if (x->m[k] != X_QUOTED && (x->b[k] == '*' || x->b[k] == '?' || x->b[k] == '['))
            magic = 1;
    if (magic) {
        // The pattern escapes what was quoted, so `"*".c` matches only `*.c`.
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
                char *d = dup_range(g.gl_pathv[k], (int)strlen(g.gl_pathv[k]));
                if (!d || !tosh_argv_push(out, d)) { globfree(&g); return 0; }
            }
            globfree(&g);
            return 1;
        }
        globfree(&g);   // nothing on a failure, but globfree() says so, not us
        if (r == GLOB_NOSPACE) return 0;
    }
    char *d = dup_range(x->b + s, e - s);
    return d && tosh_argv_push(out, d);
}

int tosh_expand(struct tosh *sh, const char *raw, int mode, struct tosh_argv *out) {
    struct xbuf x = { 0 };
    int rc = 0;
    if (fill(sh, raw, &x) < 0) { rc = -1; goto done; }
    if (x.oom) goto oom;
    if (mode == TOSH_X_ONE) {
        char *d = dup_range(x.b ? x.b : "", x.n);
        if (!d || !tosh_argv_push(out, d)) goto oom;
        goto done;
    }
    // Field splitting, at the blanks an unquoted expansion produced.
    int s = 0, q = 0;
    for (int k = 0; k <= x.n; k++) {
        int sep = k == x.n || (x.m[k] == X_EXP && is_blank(x.b[k]));
        if (!sep) continue;
        int quoted = 0;
        while (q < x.nq && x.quotes[q] <= k) { if (x.quotes[q] >= s) quoted = 1; q++; }
        if (k > s || quoted) {
            if (!field(&x, s, k, out)) goto oom;
        }
        s = k + 1;
    }
    goto done;
oom:
    tosh_err(sh, "tosh: out of memory expanding a word\n");
    rc = -1;
done:
    free(x.b);
    free(x.m);
    free(x.quotes);
    return rc;
}
