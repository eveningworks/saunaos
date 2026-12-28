// tosh's reader: text into a tree (tosh_internal.h's struct tosh_node).
// tosh.c runs the result.
//
// NOTHING IS EXPANDED HERE. The reader decides where words end, which
// words are `if` or `done`, and what each `$( )` holds; a word keeps its
// quotes and its `$` until its command runs -- so `cd /tmp; ls *` globs
// in /tmp. Aliases are the exception: POSIX replaces them while reading,
// so one defined on a line takes effect from the next line, as in bash.
//
// **READING IS DRIVEN BY THE GRAMMAR, NOT DONE BEFORE IT**, because what
// characters mean depends on where they stand: `if` is a word in `echo
// if`, a `)` ends a pattern in `case`, and an alias or a here-document
// changes what comes next. So the parser asks for one token at a time,
// saying what it would accept (K_*).
//
// Memory is an arena per command, so no path here frees a node.
#include "base/tosh_internal.h"
#include "base/uappend.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Nesting past this is refused: the reader and the runner both recurse.
#define DEPTH_MAX 500

// --- memory -------------------------------------------------------------------

struct tosh_chunk {
    struct tosh_chunk *next;
    size_t used, cap;
    _Alignas(16) char data[];
};

static void *palloc(struct tosh_prog *g, size_t n) {
    n = (n + 15) & ~(size_t)15;
    struct tosh_chunk *c = g->chunks;
    if (!c || c->cap - c->used < n) {
        size_t cap = n > 2000 ? n : 2000;
        c = malloc(sizeof *c + cap);
        if (!c) return 0;
        c->used = 0;
        c->cap = cap;
        c->next = g->chunks;
        g->chunks = c;
    }
    void *p = c->data + c->used;
    c->used += n;
    memset(p, 0, n);
    return p;
}

void tosh_prog_unref(struct tosh_prog *g) {
    if (!g || --g->refs > 0) return;
    for (struct tosh_chunk *c = g->chunks, *next; c; c = next) {
        next = c->next;
        free(c);
    }
    free(g);
}

// --- the input ------------------------------------------------------------------

// Text being read: the caller's, or an alias's value pushed in front of
// it. **THE END OF AN ALIAS ENDS A WORD** -- it is popped only when the
// next token is asked for, so the alias is still in force while its last
// word is looked up, which is what stops `alias ls='ls -F'` recursing.
struct input {
    const char *p;
    struct tosh_reader *from;   // where another line may come from, or NULL
    const char *text;           // where a string's text starts
    char *own;              // an alias's value, freed when it is popped
    char *alias;            // ...and its name
    struct input *up;       // what follows it
    struct input *outer;    // a backquote's text: the inputs around it
};

// What the grammar would take next.
enum { K_WORD = 1, K_ALIAS = 2, K_NL = 4, K_FILE = 8 };   // reserved words, an alias, blank lines, a redirection's word

enum {
    T_EOF, T_NL, T_WORD, T_REDIR, T_HERE,
    T_AND, T_OR, T_SEMI, T_DSEMI, T_AMP, T_PIPE, T_LPAREN, T_RPAREN,
};

struct token {
    int kind, line;
    int redir, fd, strip;      // T_REDIR, T_HERE
    int after_alias;           // follows an alias ending in a blank: one too
    struct tosh_word *w;
};

struct pending { struct tosh_redir *r; char *end; int strip; struct pending *next; };

struct parser {
    struct tosh *sh;
    struct tosh_prog *g;
    struct input *in;
    struct token tok;
    int have;
    int after_alias;
    int line;
    int depth;
    int nested;                // inside a backquote's text: its end is not the text's
    struct pending *here;      // `<<` whose text starts after this line
    int bad, more, quiet;
};

static void *pnew(struct parser *p, size_t n) {
    void *m = palloc(p->g, n);
    if (!m && !p->bad) {
        p->bad = 1;
        if (!p->quiet) tosh_say(p->sh, "out of memory reading the line");
    }
    return m;
}

static void fail(struct parser *p, const char *a, const char *b, const char *c) {
    if (p->bad) return;
    p->bad = 1;
    if (p->quiet) return;
    p->sh->line = p->line;
    tosh_say(p->sh, a, b ? b : "", c ? c : "");
}

// The text ran out inside something. At a prompt that asks for another line.
static void fail_end(struct parser *p, const char *a, const char *b, const char *c) {
    if (!p->bad && !p->nested) p->more = 1;
    fail(p, a, b, c);
}

// Another line from the descriptor behind the innermost input, onto what
// is there: 0 when there is none. **A BYTE AT A TIME**, never past the
// newline: a program this script starts reads what follows.
static int refill(struct parser *p) {
    struct tosh_reader *r = p->in->from;
    if (!r || r->fd < 0) return 0;
    size_t at = r->buf ? (size_t)(p->in->p - r->buf) : 0, was = r->len;
    for (char c = 0; c != '\n';) {
        ssize_t n = read(r->fd, &c, 1);
        if (n < 0 && errno == EINTR) {
            tosh_poll(p->sh);
            if (!tosh_stopping(p->sh)) continue;
        }
        if (n <= 0) break;
        if (!c) continue;
        if (r->len + 2 > r->cap) {
            size_t cap = r->cap ? r->cap * 2 : 256;
            char *b = realloc(r->buf, cap);
            if (!b) { fail(p, "out of memory reading the line", 0, 0); break; }
            r->buf = b;
            r->cap = cap;
        }
        r->buf[r->len++] = c;
    }
    if (r->len == was) return 0;
    r->buf[r->len] = '\0';
    p->in->p = r->buf + at;     // it may have moved
    return 1;
}

// The byte at the front as it stands, 0 at the end.
static int raw(struct parser *p) {
    if (!*p->in->p) refill(p);
    return (unsigned char)*p->in->p;
}

// The character at the front, 0 at the end. A backslash before a newline
// joins the lines, everywhere but in single quotes and comments.
static int pk(struct parser *p) {
    while (raw(p) == '\\' && p->in->p[1] == '\n') {
        p->in->p += 2;
        p->line++;
        if (!raw(p) && !p->in->up && !p->nested) p->more = 1;
    }
    return (unsigned char)*p->in->p;
}

static void pop_input(struct parser *p) {
    struct input *i = p->in;
    size_t n = strlen(i->own);
    if (n && (i->own[n - 1] == ' ' || i->own[n - 1] == '\t')) p->after_alias = 1;
    p->in = i->up;
    free(i->own);
    free(i->alias);
    free(i);
}

static int alias_active(const struct parser *p, const char *name) {
    for (const struct input *i = p->in; i; i = i->up ? i->up : i->outer)
        if (i->alias && strcmp(i->alias, name) == 0) return 1;
    return 0;
}

static int push_alias(struct parser *p, const char *name, const char *value) {
    struct input *i = calloc(1, sizeof *i);
    if (i) { i->own = strdup(value); i->alias = strdup(name); }
    if (!i || !i->own || !i->alias) {
        if (i) { free(i->own); free(i->alias); free(i); }
        fail(p, "out of memory reading the line", 0, 0);
        return 0;
    }
    i->p = i->text = i->own;
    i->up = p->in;
    p->in = i;
    return 1;
}

// --- words -----------------------------------------------------------------------

struct wbuf {
    char *b;
    int n, cap, oom;
    struct tosh_span *first, **tail;
};

static void put(struct wbuf *w, int c) {
    if (w->n + 1 >= w->cap) {
        int nc = w->cap ? w->cap * 2 : 32;
        char *b = realloc(w->b, (size_t)nc);
        if (!b) { w->oom = 1; return; }
        w->b = b;
        w->cap = nc;
    }
    w->b[w->n++] = (char)c;
}

// Moves the front character into the word.
static void take(struct parser *p, struct wbuf *w) {
    if (*p->in->p == '\n') p->line++;
    put(w, *p->in->p++);
}

static struct tosh_word *word_done(struct parser *p, struct wbuf *w) {
    struct tosh_word *r = p->bad ? 0 : pnew(p, sizeof *r);
    char *t = r ? pnew(p, (size_t)w->n + 1) : 0;
    if (t) {
        if (w->n) memcpy(t, w->b, (size_t)w->n);
        r->text = t;
        r->len = w->n;
        r->spans = w->first;
        r->plain = !strpbrk(t, "'\"\\$`*?[~") || strcmp(t, "[") == 0;
        if (w->oom) fail(p, "out of memory reading the line", 0, 0);
    }
    free(w->b);
    return p->bad ? 0 : r;
}

static struct tosh_span *span_open(struct parser *p, struct wbuf *w, int at) {
    struct tosh_span *s = pnew(p, sizeof *s);
    if (!s) return 0;
    s->at = at;
    if (!w->tail) w->tail = &w->first;
    *w->tail = s;           // before what is inside it, so they stay in order
    w->tail = &s->next;
    return s;
}

// A place in the innermost input to come back to. An offset, since a
// refill may move the text.
static const char *start(const struct input *in) {
    return in->from && in->from->buf ? in->from->buf : in->text;
}
static size_t offset(const struct parser *p) { return (size_t)(p->in->p - start(p->in)); }

static struct tosh_node *parse_list(struct parser *p, int top);
static struct token *peek(struct parser *p, int want);
static void unexpected(struct parser *p, const char *inside);
static void read_heres(struct parser *p);

static void squote(struct parser *p, struct wbuf *w) {
    take(p, w);
    while (raw(p) && *p->in->p != '\'') take(p, w);
    if (!*p->in->p) { fail_end(p, "unterminated quote", 0, 0); return; }
    take(p, w);
}

// A backslash and the character it covers.
static void escape(struct parser *p, struct wbuf *w) {
    take(p, w);
    if (!raw(p)) { fail_end(p, "nothing after the backslash", 0, 0); return; }
    take(p, w);
}

static void dollar(struct parser *p, struct wbuf *w, int dq);
static void backquote(struct parser *p, struct wbuf *w, int dq);

static void dquote(struct parser *p, struct wbuf *w) {
    take(p, w);
    while (!p->bad) {
        int c = pk(p);
        if (!c) { fail_end(p, "unterminated quote", 0, 0); return; }
        if (c == '"') { take(p, w); return; }
        if (c == '\\') escape(p, w);
        else if (c == '$') dollar(p, w, 1);
        else if (c == '`') backquote(p, w, 1);
        else take(p, w);
    }
}

// `$( list )`, the `(` in front. The text goes into the word as it was
// typed, for `jobs` to show; what runs is the tree.
static void command_subst(struct parser *p, struct wbuf *w) {
    struct tosh_span *s = span_open(p, w, w->n - 1);
    if (!s) return;
    struct input *in = p->in;
    size_t from = offset(p);
    in->p++;
    struct token tok = p->tok;
    int have = p->have, after = p->after_alias;
    p->have = p->after_alias = 0;
    p->depth++;
    s->cmd = 1;
    s->list = parse_list(p, 0);
    if (!p->bad) {
        struct token *t = peek(p, 0);
        if (t->kind == T_EOF) fail_end(p, "`$(` with no `)`", 0, 0);
        else if (t->kind != T_RPAREN) unexpected(p, "$(");
    }
    p->depth--;
    if (p->bad) return;
    if (p->in != in) { fail(p, "`$(` with no `)` in an alias", 0, 0); return; }
    p->tok = tok;
    p->have = have;
    p->after_alias = after;
    for (const char *c = start(in) + from; c < in->p; c++) put(w, *c);
    s->end = w->n;
}

// `$(( ... ))`, the first `(` in front. 0 when its parentheses end
// otherwise: then it was a `$(` whose list starts with a subshell.
static int arithmetic(struct parser *p, struct wbuf *w) {
    size_t from = offset(p);
    int line = p->line, n = w->n, depth = 0;
    struct tosh_span *first = w->first, **tail = w->tail;
    struct tosh_span *s = span_open(p, w, w->n - 1);
    if (!s) return 1;
    take(p, w);
    take(p, w);
    while (!p->bad) {
        int c = pk(p);
        if (!c) { fail_end(p, "`$((` with no `))`", 0, 0); return 1; }
        if (c == ')' && depth == 0) {
            take(p, w);
            if (pk(p) == ')') { take(p, w); s->end = w->n; return 1; }
            p->in->p = start(p->in) + from;
            p->line = line;
            w->n = n;
            w->first = first;
            w->tail = tail;
            if (tail) *tail = 0;
            return 0;
        }
        if (c == '(') depth++;
        if (c == ')') depth--;
        if (c == '\\') escape(p, w);
        else if (c == '$') dollar(p, w, 1);
        else if (c == '`') backquote(p, w, 1);
        else take(p, w);
    }
    return 1;
}

// `${NAME op word}`, the `{` in front. **IN DOUBLE QUOTES A `'` IS TEXT in
// `${x:-it's}` AND A QUOTE in `${x%'*'}`**: a pattern has quoting of its
// own (POSIX), so the operator decides. brace() in tosh_expand.c reads it
// the same way.
static void braces(struct parser *p, struct wbuf *w, int dq) {
    struct tosh_span *s = span_open(p, w, w->n - 1);
    if (!s) return;
    if (++p->depth > DEPTH_MAX) { fail(p, "nested too deeply", 0, 0); return; }
    take(p, w);
    int name = w->n;
    // The name first, so the `#` of `${#x}` and `$#` is not a pattern's.
    if (pk(p) == '#') take(p, w);
    while ((pk(p) == '_' || (pk(p) >= '0' && pk(p) <= '9') || (pk(p) >= 'a' && pk(p) <= 'z') ||
            (pk(p) >= 'A' && pk(p) <= 'Z'))) take(p, w);
    if (w->n == name && pk(p) && strchr("@*?$!-", pk(p))) take(p, w);
    int pattern = pk(p) == '%' || pk(p) == '#';
    if (pattern) dq = 0;
    while (!p->bad) {
        int c = pk(p);
        if (!c) { fail_end(p, "`${` with no `}`", 0, 0); return; }
        if (c == '}') { take(p, w); s->end = w->n; p->depth--; return; }
        if (c == '\\') escape(p, w);
        else if (c == '\'' && !dq) squote(p, w);
        else if (c == '"') dquote(p, w);
        else if (c == '$') dollar(p, w, dq);
        else if (c == '`') backquote(p, w, dq);
        else take(p, w);
    }
}

static void dollar(struct parser *p, struct wbuf *w, int dq) {
    take(p, w);
    int c = pk(p);
    if (c == '(') {
        if (++p->depth > DEPTH_MAX) { fail(p, "nested too deeply", 0, 0); return; }
        if (p->in->p[1] != '(' || !arithmetic(p, w)) command_subst(p, w);
        p->depth--;
    } else if (c == '{') {
        braces(p, w, dq);
    } else if (c && strchr("$?!#@*-", c)) {
        take(p, w);         // `$$(x)` is the pid, then a `(`
    }
}

// `` `list` ``: the text to the closing one, a backslash before ` \ $
// (and, in double quotes, ") taken off, read as commands of its own.
static void backquote(struct parser *p, struct wbuf *w, int dq) {
    struct tosh_span *s = span_open(p, w, w->n);
    if (!s) return;
    if (++p->depth > DEPTH_MAX) { fail(p, "nested too deeply", 0, 0); return; }
    struct wbuf t = { 0 };
    int line = p->line;
    take(p, w);
    for (;;) {
        int c = pk(p);
        if (!c) { free(t.b); fail_end(p, "a backquote with no other", 0, 0); return; }
        if (c == '`') { take(p, w); break; }
        if (c == '\\' && p->in->p[1]) {
            int e = p->in->p[1];
            if (!(e == '`' || e == '\\' || e == '$' || (dq && e == '"'))) put(&t, '\\');
            put(&t, e);
            take(p, w);
            take(p, w);
            continue;
        }
        put(&t, c);
        take(p, w);
    }
    s->end = w->n;
    put(&t, 0);
    if (t.oom || w->oom) { free(t.b); fail(p, "out of memory reading the line", 0, 0); return; }

    struct input text = { .p = t.b, .text = t.b, .outer = p->in };
    struct input *in = p->in;
    struct token tok = p->tok;
    struct pending *here = p->here;
    int have = p->have, after = p->after_alias, after_line = p->line;
    p->in = &text;
    p->here = 0;
    p->have = p->after_alias = 0;
    p->line = line;
    p->nested++;
    s->cmd = 1;
    s->list = parse_list(p, 0);
    if (!p->bad && peek(p, 0)->kind != T_EOF) unexpected(p, 0);
    while (p->here && !p->bad) read_heres(p);      // a `<<` whose text never came: empty
    p->nested--;
    while (p->in != &text && p->in->up) pop_input(p);   // left by an error
    p->in = in;
    p->tok = tok;
    p->have = have;
    p->here = here;
    p->after_alias = after;
    p->line = after_line;
    p->depth--;
    free(t.b);
}

static int is_blank(int c) { return c == ' ' || c == '\t' || c == '\r'; }
static int is_meta(int c) { return c && strchr("|&;()<>", c); }

static struct tosh_word *read_word(struct parser *p) {
    struct wbuf w = { 0 };
    while (!p->bad) {
        int c = pk(p);
        if (!c || is_blank(c) || c == '\n' || is_meta(c)) break;
        if (c == '\\') escape(p, &w);
        else if (c == '\'') squote(p, &w);
        else if (c == '"') dquote(p, &w);
        else if (c == '$') dollar(p, &w, 0);
        else if (c == '`') backquote(p, &w, 0);
        else take(p, &w);
    }
    return word_done(p, &w);
}

// --- here-documents ----------------------------------------------------------------

// The text of one `<<`, from the line in front to its delimiter. Read as
// text first, then for its `$` -- quotes in it are ordinary characters.
static void read_here(struct parser *p, struct pending *h) {
    struct wbuf t = { 0 };
    size_t el = strlen(h->end);
    int line = p->line;
    for (;;) {
        int any = raw(p);
        const char *s = p->in->p;
        if (!any) {
            // Taken to the end of the script, as dash has it; a prompt asks on.
            if (!p->nested && !p->in->up) p->more = 1;
            break;
        }
        if (h->strip) while (*s == '\t') s++;
        const char *e = s + strcspn(s, "\n");
        p->in->p = *e ? e + 1 : e;
        p->line++;
        if ((size_t)(e - s) == el && memcmp(s, h->end, el) == 0) break;
        // A backslash that joins lines keeps the next from being the delimiter.
        for (;;) {
            for (; s < e; s++) put(&t, *s);
            put(&t, '\n');
            int joined = 0;
            if (!h->r->literal)
                for (int k = t.n - 2; k >= 0 && t.b[k] == '\\'; k--) joined = !joined;
            if (!joined || !raw(p)) break;
            s = p->in->p;
            e = s + strcspn(s, "\n");
            p->in->p = *e ? e + 1 : e;
            p->line++;
        }
    }
    put(&t, 0);
    if (t.oom) { free(t.b); fail(p, "out of memory reading the line", 0, 0); return; }
    if (h->r->literal) {
        t.n--;
        h->r->word = word_done(p, &t);
        return;
    }
    struct input text = { .p = t.b, .text = t.b, .outer = p->in }, *in = p->in;
    struct wbuf w = { 0 };
    int after = p->line;
    p->in = &text;
    p->line = line;
    p->nested++;
    for (int c; !p->bad && (c = pk(p)) != 0;) {
        if (c == '\\' && p->in->p[1]) escape(p, &w);
        else if (c == '$') dollar(p, &w, 1);
        else if (c == '`') backquote(p, &w, 1);
        else take(p, &w);
    }
    p->nested--;
    p->in = in;
    p->line = after;
    free(t.b);
    h->r->word = word_done(p, &w);
}

static void read_heres(struct parser *p) {
    struct pending *h = p->here;
    p->here = 0;
    for (; h && !p->bad; h = h->next) read_here(p, h);
}

// The delimiter's own text: quotes off, and whether there were any.
static char *here_end(struct parser *p, const struct tosh_word *w, int *quoted) {
    char *d = pnew(p, (size_t)w->len + 1);
    if (!d) return 0;
    int n = 0;
    char q = 0;
    for (const char *s = w->text; *s; s++) {
        if (*s == '\\' && q != '\'' && s[1]) { *quoted = 1; d[n++] = *++s; }
        else if (q ? *s == q : (*s == '\'' || *s == '"')) { *quoted = 1; q = q ? 0 : *s; }
        else d[n++] = *s;
    }
    d[n] = '\0';
    return d;
}

// --- tokens -----------------------------------------------------------------------

static const struct { char s[4]; int kind, redir; } OPS[] = {   // longest first
    { "<<-", T_HERE, R_HERE }, { "&&", T_AND, 0 }, { "||", T_OR, 0 }, { ";;", T_DSEMI, 0 },
    { "<<", T_HERE, R_HERE }, { ">>", T_REDIR, R_APPEND }, { "<&", T_REDIR, R_DUP },
    { ">&", T_REDIR, R_DUP }, { "<>", T_REDIR, R_RDWR }, { ">|", T_REDIR, R_CLOBBER },
    { "&", T_AMP, 0 }, { "|", T_PIPE, 0 }, { ";", T_SEMI, 0 }, { "(", T_LPAREN, 0 },
    { ")", T_RPAREN, 0 }, { "<", T_REDIR, R_IN }, { ">", T_REDIR, R_OUT },
};

static void lex(struct parser *p, int want) {
    struct token *t = &p->tok;
    memset(t, 0, sizeof *t);
    for (;;) {
        while (is_blank(pk(p))) p->in->p++;
        if (!pk(p) && p->in->up) { pop_input(p); continue; }
        break;
    }
    if (pk(p) == '#') while (*p->in->p && *p->in->p != '\n') p->in->p++;
    t->line = p->line;
    t->after_alias = p->after_alias;
    p->after_alias = 0;
    int c = pk(p);
    if (!c) { t->kind = T_EOF; return; }
    if (c == '\n') {
        p->in->p++;
        p->line++;
        t->kind = T_NL;
        if (p->here) read_heres(p);
        return;
    }
    // `2>`: a digit touching a `<` or `>` names its descriptor -- but not
    // in a redirection's own word: in `2>&1>f` the 1 is the `&`'s.
    int digits = 0;
    if (!(want & K_FILE)) while (p->in->p[digits] >= '0' && p->in->p[digits] <= '9') digits++;
    if (p->in->p[digits] != '<' && p->in->p[digits] != '>') digits = 0;
    if (digits > 1) {
        fail(p, "only 0 to 9 can be redirected (put a space before the `>` to pass a number)", 0, 0);
        return;
    }
    if (digits || is_meta(c)) {
        const char *s = p->in->p + digits;
        for (size_t i = 0; i < sizeof OPS / sizeof OPS[0]; i++) {
            size_t n = strlen(OPS[i].s);
            if (strncmp(s, OPS[i].s, n) != 0) continue;
            t->kind = OPS[i].kind;
            t->redir = OPS[i].redir;
            t->strip = n == 3;
            t->fd = digits ? c - '0' : *s == '<' ? 0 : 1;
            p->in->p = s + n;
            return;
        }
    }
    t->kind = T_WORD;
    t->w = read_word(p);
}

static int is_word(const struct token *t, const char *s) {
    return t->kind == T_WORD && t->w && strcmp(t->w->text, s) == 0;
}

static const char *const RESERVED[] = {
    "!", "{", "}", "case", "do", "done", "elif", "else", "esac", "fi", "for", "if", "then",
    "until", "while", 0
};

static int is_reserved(const struct token *t) {
    for (int i = 0; RESERVED[i]; i++) if (is_word(t, RESERVED[i])) return 1;
    return 0;
}

// The next token, not taken. After an error it is an endless T_EOF.
static struct token *peek(struct parser *p, int want) {
    for (;;) {
        if (!p->have && !p->bad) { lex(p, want); p->have = 1; }
        if (p->bad) { memset(&p->tok, 0, sizeof p->tok); return &p->tok; }
        struct token *t = &p->tok;
        if (t->kind == T_NL && (want & K_NL)) { p->have = 0; continue; }
        if (t->kind != T_WORD || !(want & K_ALIAS) || ((want & K_WORD) && is_reserved(t))) return t;
        const char *val = tosh_alias_get(p->sh, t->w->text, t->w->len);
        if (!val || alias_active(p, t->w->text)) return t;
        if (push_alias(p, t->w->text, val)) p->have = 0;
    }
}

static void unexpected(struct parser *p, const char *inside) {
    if (p->bad) return;
    const struct token *t = &p->tok;
    if (t->kind == T_EOF) {
        if (inside) fail_end(p, p->sh->script ? "the script ends inside `" : "the line ends inside `", inside, "`");
        else fail_end(p, "the line ends too early", 0, 0);
        return;
    }
    const char *s = "a new line";
    if (t->kind == T_WORD) s = t->w->text;
    else for (size_t i = 0; i < sizeof OPS / sizeof OPS[0]; i++)
        if (OPS[i].kind == t->kind && OPS[i].redir == t->redir) s = OPS[i].s;
    fail(p, "syntax error near `", s, "`");
}

static int accept_word(struct parser *p, const char *s, const char *inside) {
    if (is_word(peek(p, K_WORD | K_ALIAS | K_NL), s)) { p->have = 0; return 1; }
    unexpected(p, inside);
    return 0;
}

// --- the grammar -------------------------------------------------------------------

static struct tosh_node *node(struct parser *p, int kind, struct tosh_node *a, struct tosh_node *b) {
    struct tosh_node *n = p->bad ? 0 : pnew(p, sizeof *n);
    if (!n) return 0;
    n->kind = kind;
    n->line = p->tok.line ? p->tok.line : p->line;
    n->a = a;
    n->b = b;
    return n;
}

// Words gathered for a node, then copied into its arena.
struct words { struct tosh_word **v; int n, cap; };

static void words_add(struct parser *p, struct words *w, struct tosh_word *x) {
    if (w->n == w->cap) {
        int nc = w->cap ? w->cap * 2 : 8;
        struct tosh_word **v = realloc(w->v, (size_t)nc * sizeof *v);
        if (!v) { fail(p, "out of memory reading the line", 0, 0); return; }
        w->v = v;
        w->cap = nc;
    }
    w->v[w->n++] = x;
}

static void words_give(struct parser *p, struct words *w, struct tosh_node *n) {
    if (n && !p->bad && (n->words = pnew(p, (size_t)(w->n + 1) * sizeof *n->words))) {
        if (w->n) memcpy(n->words, w->v, (size_t)w->n * sizeof *w->v);
        n->nword = w->n;
    }
    free(w->v);
}

static struct tosh_redir *parse_redir(struct parser *p) {
    struct token op = p->tok;
    p->have = 0;
    struct token *t = peek(p, K_FILE);
    if (t->kind != T_WORD) {
        if (t->kind == T_EOF) fail_end(p, "expected a filename after the redirect", 0, 0);
        else fail(p, "expected a filename after the redirect", 0, 0);
        return 0;
    }
    struct tosh_redir *r = pnew(p, sizeof *r);
    if (!r) return 0;
    struct tosh_word *w = t->w;
    p->have = 0;
    r->kind = op.redir;
    r->fd = op.fd;
    r->word = w;
    if (r->kind == R_DUP && !w->spans && !strpbrk(w->text, "$'\"\\") &&
        (w->len != 1 || !strchr("0123456789-", w->text[0]))) {
        fail(p, "expected 0 to 9, or -, after `>&`, as in 2>&1", 0, 0);
        return 0;
    }
    if (r->kind == R_HERE) {
        struct pending *h = pnew(p, sizeof *h), **at = &p->here;
        if (!h) return 0;
        h->end = here_end(p, w, &r->literal);
        if (!h->end) return 0;
        h->r = r;
        h->strip = op.strip;
        r->word = 0;
        while (*at) at = &(*at)->next;
        *at = h;
    }
    return r;
}

static void redirs(struct parser *p, struct tosh_node *n) {
    struct tosh_redir **at = &n->redirs;
    while (peek(p, 0)->kind == T_REDIR || peek(p, 0)->kind == T_HERE) {
        if (!(*at = parse_redir(p))) return;
        at = &(*at)->next;
    }
}

static struct tosh_node *command(struct parser *p, const char *after);

static struct tosh_node *simple(struct parser *p) {
    struct tosh_node *n = node(p, N_SIMPLE, 0, 0);
    struct tosh_redir **at = n ? &n->redirs : 0;
    struct words w = { 0 };
    int nassign = 0;
    while (n && !p->bad) {
        int cmd = w.n == nassign;     // the command's own word is still to come
        struct token *t = peek(p, cmd ? K_ALIAS : 0);
        if (t->kind == T_WORD && !cmd && t->after_alias) t = peek(p, K_ALIAS);
        if (t->kind == T_WORD) {
            p->have = 0;
            if (cmd && tosh_assign_len(t->w->text)) nassign++;
            words_add(p, &w, t->w);
        } else if (t->kind == T_REDIR || t->kind == T_HERE) {
            if (!(*at = parse_redir(p))) break;
            at = &(*at)->next;
        } else if (t->kind == T_LPAREN && w.n == 1 && !nassign && !n->redirs &&
                   tosh_valid_name(w.v[0]->text, w.v[0]->len)) {
            struct token lp = *t;
            p->have = 0;
            if (peek(p, 0)->kind != T_RPAREN) {   // `echo (a)`
                if (p->tok.kind != T_EOF) p->tok = lp;
                unexpected(p, "()");
                break;
            }
            p->have = 0;
            n->kind = N_FUNC;
            peek(p, K_WORD | K_ALIAS | K_NL);
            n->a = command(p, "()");
            break;
        } else {
            break;
        }
    }
    if (n) n->nassign = nassign;
    words_give(p, &w, n);
    return n;
}

static struct tosh_node *body(struct parser *p, const char *inside) {
    struct tosh_node *l = parse_list(p, 0);
    if (!l && !p->bad) { peek(p, 0); unexpected(p, inside); }
    return l;
}

static struct tosh_node *do_group(struct parser *p, const char *inside) {
    if (!accept_word(p, "do", inside)) return 0;
    struct tosh_node *l = body(p, inside);
    accept_word(p, "done", inside);
    return l;
}

static struct tosh_node *parse_if(struct parser *p) {   // after `if` or `elif`
    struct tosh_node *n = node(p, N_IF, 0, 0);
    if (!n) return 0;
    n->a = body(p, "if");
    accept_word(p, "then", "if");
    n->b = body(p, "if");
    struct token *t = peek(p, K_WORD | K_ALIAS | K_NL);
    if (is_word(t, "elif")) {
        p->have = 0;
        if (++p->depth > DEPTH_MAX) { fail(p, "nested too deeply", 0, 0); return 0; }
        n->c = parse_if(p);      // takes the `fi`
        p->depth--;
        return n;
    }
    if (is_word(t, "else")) { p->have = 0; n->c = body(p, "if"); }
    accept_word(p, "fi", "if");
    return n;
}

static struct tosh_node *parse_for(struct parser *p) {
    struct tosh_node *n = node(p, N_FOR, 0, 0);
    struct words w = { 0 };
    struct token *t = peek(p, 0);
    if (t->kind != T_WORD || !tosh_valid_name(t->w->text, t->w->len)) unexpected(p, "for");
    else { words_add(p, &w, t->w); p->have = 0; }
    int semi = 0;
    if (peek(p, 0)->kind == T_SEMI) { p->have = 0; semi = 1; }
    if (!semi && is_word(peek(p, K_NL), "in")) {
        p->have = 0;
        if (n) n->has_in = 1;
        while (peek(p, 0)->kind == T_WORD) { words_add(p, &w, p->tok.w); p->have = 0; }
        if (p->tok.kind == T_SEMI || p->tok.kind == T_NL) p->have = 0;
        else unexpected(p, "for");
    }
    words_give(p, &w, n);
    if (n) n->a = do_group(p, "for");
    return n;
}

static struct tosh_node *parse_case(struct parser *p) {
    struct tosh_node *n = node(p, N_CASE, 0, 0);
    struct words w = { 0 };
    if (peek(p, 0)->kind != T_WORD) unexpected(p, "case");
    else { words_add(p, &w, p->tok.w); p->have = 0; }
    words_give(p, &w, n);
    if (!is_word(peek(p, K_NL), "in")) unexpected(p, "case");
    p->have = 0;
    struct tosh_node **at = n ? &n->a : 0;
    while (n && !p->bad) {
        struct token *t = peek(p, K_NL);
        if (is_word(t, "esac")) { p->have = 0; break; }
        if (t->kind == T_LPAREN) p->have = 0;
        struct tosh_node *item = node(p, N_ITEM, 0, 0);
        struct words pat = { 0 };
        for (;;) {
            if (peek(p, 0)->kind != T_WORD) { unexpected(p, "case"); break; }
            words_add(p, &pat, p->tok.w);
            p->have = 0;
            int k = peek(p, 0)->kind;
            if (k != T_PIPE && k != T_RPAREN) { unexpected(p, "case"); break; }
            p->have = 0;
            if (k == T_RPAREN) break;
        }
        words_give(p, &pat, item);
        if (!item || p->bad) break;
        item->a = parse_list(p, 0);
        *at = item;
        at = &item->next;
        if (peek(p, K_NL)->kind == T_DSEMI) { p->have = 0; continue; }
        accept_word(p, "esac", "case");    // the last `;;` may be left out
        break;
    }
    return n;
}

// One command. `after`: what it must follow, for an error at the end.
static struct tosh_node *command(struct parser *p, const char *after) {
    if (++p->depth > DEPTH_MAX) { fail(p, "nested too deeply", 0, 0); return 0; }
    struct token *t = peek(p, K_WORD | K_ALIAS);
    struct tosh_node *n = 0;
    if (t->kind == T_LPAREN) {
        n = node(p, N_SUBSHELL, 0, 0);
        p->have = 0;
        if (n) n->a = body(p, "(");
        if (!p->bad) { if (peek(p, K_NL)->kind != T_RPAREN) unexpected(p, "("); p->have = 0; }
    } else if (is_word(t, "{")) {
        n = node(p, N_GROUP, 0, 0);
        p->have = 0;
        if (n) n->a = body(p, "{");
        accept_word(p, "}", "{");
    } else if (is_word(t, "if")) {
        p->have = 0;
        n = parse_if(p);
    } else if (is_word(t, "while") || is_word(t, "until")) {
        const char *k = t->w->text;
        n = node(p, *k == 'w' ? N_WHILE : N_UNTIL, 0, 0);
        p->have = 0;
        if (n) { n->a = body(p, k); n->b = do_group(p, k); }
    } else if (is_word(t, "for")) {
        p->have = 0;
        n = parse_for(p);
    } else if (is_word(t, "case")) {
        p->have = 0;
        n = parse_case(p);
    } else if (t->kind == T_REDIR || t->kind == T_HERE || (t->kind == T_WORD && !is_reserved(t))) {
        n = simple(p);
        p->depth--;
        return n;
    } else if (t->kind == T_EOF && after) {
        fail_end(p, "the line ends after `", after, "`");
    } else {
        unexpected(p, 0);
    }
    if (n) redirs(p, n);
    p->depth--;
    return p->bad ? 0 : n;
}

static struct tosh_node *pipeline(struct parser *p, const char *after) {
    int not = 0;
    while (is_word(peek(p, K_WORD | K_ALIAS), "!")) { p->have = 0; not = !not; after = "!"; }
    struct tosh_node *n = command(p, after);
    if (n && peek(p, 0)->kind == T_PIPE) {
        n = node(p, N_PIPE, n, 0);
        struct tosh_node *last = n ? n->a : 0;
        while (last && peek(p, 0)->kind == T_PIPE) {
            p->have = 0;
            peek(p, K_NL);
            last = last->next = command(p, "|");
        }
    }
    return not ? node(p, N_NOT, n, 0) : n;
}

static struct tosh_node *and_or(struct parser *p) {
    struct tosh_node *n = pipeline(p, 0);
    while (n && (peek(p, 0)->kind == T_AND || p->tok.kind == T_OR)) {
        int and = p->tok.kind == T_AND;
        p->have = 0;
        peek(p, K_NL);
        struct tosh_node *b = pipeline(p, and ? "&&" : "||");
        n = node(p, and ? N_AND : N_OR, n, b);
    }
    return p->bad ? 0 : n;
}

// Commands joined by `;`, `&` and, unless `top`, new lines -- to the
// token that ends the construct they are in, which is the caller's to
// check. `top`: to the end of the line, taken.
static struct tosh_node *parse_list(struct parser *p, int top) {
    struct tosh_node *first = 0, *last = 0;
    int n = 0;
    while (!p->bad) {
        struct token *t = peek(p, K_WORD | K_ALIAS | (top ? 0 : K_NL));
        if (t->kind == T_EOF) break;
        if (top && t->kind == T_NL) { p->have = 0; break; }
        if (!top && (t->kind == T_RPAREN || t->kind == T_DSEMI ||
                     (is_reserved(t) && strchr("tdef}", t->w->text[0]) && !is_word(t, "for")))) break;
        struct tosh_node *c = and_or(p);
        if (!c) break;
        int sep = peek(p, 0)->kind;
        if (sep == T_AMP) c = node(p, N_BG, c, 0);
        if (!c) break;
        if (last) last->next = c; else first = c;
        last = c;
        n++;
        if (sep == T_AMP || sep == T_SEMI) { p->have = 0; continue; }
        if (sep == T_NL) continue;
        if (top && sep != T_EOF) unexpected(p, 0);
        break;
    }
    if (p->bad) return 0;
    return n > 1 ? node(p, N_SEQ, first, 0) : first;
}

static int parse(struct tosh *sh, struct tosh_reader *r, int quiet, int *more,
                 struct tosh_prog **out) {
    if (r->fd >= 0) {            // the last command's lines are done with
        r->len = 0;
        r->p = r->buf ? r->buf : "";
        if (r->buf) r->buf[0] = '\0';
    }
    struct input base = { .p = r->p, .text = r->p, .from = r };
    struct parser p = { .sh = sh, .in = &base, .line = r->line, .quiet = quiet };
    int was = sh->line, got = -1;
    p.g = calloc(1, sizeof *p.g);
    if (!p.g) { if (!quiet) tosh_say(sh, "out of memory"); return -1; }
    p.g->refs = 1;
    // Blank lines and comments are skipped here, not answered as an empty
    // command: the status of the last one stands.
    while (!p.bad && !p.g->list && peek(&p, K_NL | K_ALIAS | K_WORD)->kind != T_EOF)
        p.g->list = parse_list(&p, 1);
    while (p.here && !p.bad) {   // `<<` on the last line, its text never came
        while (p.in->up) pop_input(&p);
        read_heres(&p);
    }
    while (p.in != &base) pop_input(&p);
    r->p = base.p;
    r->line = p.line;
    if (!p.bad) { sh->line = was; got = p.g->list != 0; }
    if (more) *more = p.more;
    if (got > 0 && out) *out = p.g;
    else tosh_prog_unref(p.g);
    return got;
}

int tosh_parse(struct tosh *sh, struct tosh_reader *r, struct tosh_prog **out) {
    return parse(sh, r, 0, 0, out);
}

int tosh_needs_more(struct tosh *sh, const char *text) {
    struct tosh_reader r = { .p = text, .line = 1, .fd = -1 };
    int more = 0;
    while (*r.p && !more) if (parse(sh, &r, 1, &more, 0) <= 0) break;
    return more;
}

// --- names ----------------------------------------------------------------------------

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

int tosh_assign_len(const char *s) {
    const char *eq = strchr(s, '=');
    if (!eq) return 0;
    int n = (int)(eq - s);
    return tosh_valid_name(s, n) ? n : 0;
}

// --- a tree as text -------------------------------------------------------------------

static void text_of(struct k_text *t, const struct tosh_node *n);

static void words_text(struct k_text *t, const struct tosh_node *n, int from, const char *sep) {
    for (int i = from; i < n->nword; i++) k_append(t, "%s%s", i > from ? sep : "", n->words[i]->text);
}

static void redirs_text(struct k_text *t, const struct tosh_redir *r, int space) {
    static const char *const OP[] = { "<", ">", ">|", ">>", "<>", ">&", "<<" };
    for (; r; r = r->next, space = 1) {
        const char *op = r->kind == R_DUP && r->fd == 0 ? "<&" : OP[r->kind];
        if (space) k_append(t, " ");
        if (r->fd != (op[0] == '<' ? 0 : 1)) k_append(t, "%d", r->fd);
        k_append(t, "%s", op);
        if (r->kind == R_HERE) k_append(t, "...");
        else k_append(t, "%s%s", r->kind == R_DUP ? "" : " ", r->word->text);
    }
}

static void joined(struct k_text *t, const struct tosh_node *n, const char *sep) {
    for (; n; n = n->next) {
        text_of(t, n);
        if (n->next) k_append(t, "%s", n->kind == N_BG ? " " : sep);
    }
}

static void text_of(struct k_text *t, const struct tosh_node *n) {
    if (!n) return;
    switch (n->kind) {
    case N_SIMPLE:   words_text(t, n, 0, " "); break;
    case N_PIPE:     joined(t, n->a, " | "); break;
    case N_SEQ:      joined(t, n->a, "; "); break;
    case N_AND:      text_of(t, n->a); k_append(t, " && "); text_of(t, n->b); break;
    case N_OR:       text_of(t, n->a); k_append(t, " || "); text_of(t, n->b); break;
    case N_NOT:      k_append(t, "! "); text_of(t, n->a); break;
    case N_BG:       text_of(t, n->a); k_append(t, " &"); break;
    case N_SUBSHELL: k_append(t, "( "); text_of(t, n->a); k_append(t, " )"); break;
    case N_GROUP:    k_append(t, "{ "); text_of(t, n->a); k_append(t, "; }"); break;
    case N_IF:
        k_append(t, "if "); text_of(t, n->a);
        k_append(t, "; then "); text_of(t, n->b);
        if (n->c) { k_append(t, "; else "); text_of(t, n->c); }
        k_append(t, "; fi");
        break;
    case N_WHILE: case N_UNTIL:
        k_append(t, n->kind == N_WHILE ? "while " : "until "); text_of(t, n->a);
        k_append(t, "; do "); text_of(t, n->b); k_append(t, "; done");
        break;
    case N_FOR:
        k_append(t, "for %s%s", n->words[0]->text, n->has_in ? " in " : "");
        words_text(t, n, 1, " ");
        k_append(t, "; do "); text_of(t, n->a); k_append(t, "; done");
        break;
    case N_CASE:
        k_append(t, "case %s in ", n->words[0]->text);
        for (const struct tosh_node *i = n->a; i; i = i->next) {
            words_text(t, i, 0, " | ");
            k_append(t, ") "); text_of(t, i->a); k_append(t, " ;; ");
        }
        k_append(t, "esac");
        break;
    case N_FUNC:     k_append(t, "%s() ", n->words[0]->text); text_of(t, n->a); break;
    }
    redirs_text(t, n->redirs, n->kind != N_SIMPLE || n->nword);
}

char *tosh_node_text(const struct tosh_node *n, int background) {
    struct k_text t;
    uappend_grow(&t);
    text_of(&t, n);
    if (background) k_append(&t, " &");
    return uappend_take(&t);
}
