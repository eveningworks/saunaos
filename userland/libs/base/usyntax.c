// Text colouring by definition files. See base/usyntax.h.
#include "base/usyntax.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/ufile.h"
#include "base/ugrow.h"
#include "base/ulog.h"

#define SYNTAX_DIR "/usr/share/syntax"

enum { R_LINE, R_SPAN, R_TOKEN, R_WORD, R_UPTO, R_KINDS };
enum { F_FIRST = 1, F_ESCAPE = 2, F_MULTI = 4, F_OPEN = 8, F_TIGHT = 16, F_EDGE = 32, F_MARK = 64, F_ONCE = 128 };

struct rule {
    int kind, style, flags;
    char *open, *close;      // close: a span's
    int nopen, nclose;
};

struct word { char *s; int style; };

struct usyntax {
    char *name;
    char **files;
    int nfiles, files_cap;
    char *chars;
    int number;              // the style of a number, or USYN_TEXT
    struct rule *rules;
    int nrules, rules_cap;
    struct word *words;      // sorted, for bsearch
    int nwords, words_cap;
};

static const char *const STYLES[USYN_STYLES] = {
    "text", "keyword", "string", "comment", "number", "preproc", "heading",
    "bold", "italic", "code", "link", "bullet", "quote", "mark",
};

static int index_of(const char *const *names, int n, const char *s) {
    for (int i = 0; i < n; i++) if (!strcmp(names[i], s)) return i;
    return -1;
}

// --- reading a definition ----------------------------------------------------

// The next word of the line at *p, quoted or bare, copied; NULL at its end.
// `*bad` for a quote that never closes.
static char *next_field(const char **p, const char *end, int *bad) {
    const char *s = *p;
    while (s < end && (*s == ' ' || *s == '\t' || *s == '\r')) s++;
    if (s >= end) { *p = s; return NULL; }
    char *out = malloc((size_t)(end - s) + 1);
    if (!out) { *bad = 1; return NULL; }
    int n = 0;
    if (*s == '"') {
        for (s++; s < end && *s != '"'; s++) {
            if (*s == '\\' && s + 1 < end) s++;
            out[n++] = *s;
        }
        if (s >= end) { free(out); *bad = 1; return NULL; }
        s++;
    } else {
        while (s < end && *s != ' ' && *s != '\t' && *s != '\r') out[n++] = *s++;
    }
    out[n] = '\0';
    *p = s;
    return out;
}

static int by_word(const void *a, const void *b) {
    return strcmp(((const struct word *)a)->s, ((const struct word *)b)->s);
}

static const char *read_rule(struct usyntax *s, int kind, const char **p, const char *end, int *bad) {
    static const char *const FLAGS[] = { "first", "escape", "multi", "open", "tight", "edge", "mark", "once" };
    struct rule r = { .kind = kind };
    char *f = next_field(p, end, bad);
    r.style = f ? index_of(STYLES, USYN_STYLES, f) : -1;
    free(f);
    if (r.style < 0) return "no such style";
    r.open = next_field(p, end, bad);
    if (kind == R_SPAN) r.close = next_field(p, end, bad);
    const char *why = NULL;
    if (!r.open || !r.open[0] || (kind == R_SPAN && (!r.close || !r.close[0]))) why = "a token is missing";
    while (!why && (f = next_field(p, end, bad))) {
        int k = index_of(FLAGS, (int)(sizeof FLAGS / sizeof FLAGS[0]), f);
        free(f);
        if (k < 0) why = "no such word after the tokens";
        else r.flags |= 1 << k;
    }
    if (!why && !UGROW(s->rules, s->rules_cap, s->nrules + 1)) why = "out of memory";
    if (why) { free(r.open); free(r.close); return why; }
    r.nopen = (int)strlen(r.open);
    r.nclose = r.close ? (int)strlen(r.close) : 0;
    s->rules[s->nrules++] = r;
    return NULL;
}

static const char *read_words(struct usyntax *s, const char **p, const char *end, int *bad) {
    char *f = next_field(p, end, bad);
    int style = f ? index_of(STYLES, USYN_STYLES, f) : -1;
    free(f);
    if (style < 0) return "no such style";
    while ((f = next_field(p, end, bad))) {
        if (!UGROW(s->words, s->words_cap, s->nwords + 1)) { free(f); return "out of memory"; }
        s->words[s->nwords++] = (struct word){ f, style };
    }
    return NULL;
}

static const char *read_line(struct usyntax *s, const char *p, const char *end) {
    static const char *const RULES[] = { "line", "span", "token", "word", "upto" };
    int bad = 0;
    const char *why = NULL;
    char *key = next_field(&p, end, &bad), *f;
    if (!key) return bad ? "a quote is not closed" : NULL;
    int kind = index_of(RULES, R_KINDS, key);
    if (key[0] == '#') { free(key); return NULL; }
    if (kind >= 0) why = read_rule(s, kind, &p, end, &bad);
    else if (!strcmp(key, "words")) why = read_words(s, &p, end, &bad);
    else if (!strcmp(key, "files")) {
        while (!why && (f = next_field(&p, end, &bad))) {
            if (UGROW(s->files, s->files_cap, s->nfiles + 1)) s->files[s->nfiles++] = f;
            else { free(f); why = "out of memory"; }
        }
    } else if (!strcmp(key, "name")) { free(s->name); s->name = next_field(&p, end, &bad); }
    else if (!strcmp(key, "chars")) { free(s->chars); s->chars = next_field(&p, end, &bad); }
    else if (!strcmp(key, "number")) {
        f = next_field(&p, end, &bad);
        s->number = f ? index_of(STYLES, USYN_STYLES, f) : -1;
        free(f);
        if (s->number < 0) { s->number = 0; why = "no such style"; }
    } else why = "no such line";
    free(key);
    return why ? why : bad ? "a quote is not closed" : NULL;
}

struct usyntax *usyntax_parse(const char *text, int len, char *err, int cap) {
    struct usyntax *s = calloc(1, sizeof *s);
    const char *why = s ? NULL : "out of memory";
    int no = 0;
    for (int i = 0; s && !why && i < len;) {
        int e = i;
        while (e < len && text[e] != '\n') e++;
        no++;
        why = read_line(s, text + i, text + e);
        i = e + 1;
    }
    if (!why && !s->name) { why = "it has no name"; no = 0; }
    if (why) {
        if (err && cap > 0) snprintf(err, (size_t)cap, "line %d: %s", no, why);
        usyntax_free(s);
        return NULL;
    }
    if (s->nwords) qsort(s->words, (size_t)s->nwords, sizeof *s->words, by_word);
    return s;
}

void usyntax_free(struct usyntax *s) {
    if (!s) return;
    for (int i = 0; i < s->nfiles; i++) free(s->files[i]);
    for (int i = 0; i < s->nwords; i++) free(s->words[i].s);
    for (int i = 0; i < s->nrules; i++) { free(s->rules[i].open); free(s->rules[i].close); }
    free(s->files);
    free(s->words);
    free(s->rules);
    free(s->name);
    free(s->chars);
    free(s);
}

const char *usyntax_name(const struct usyntax *s) { return s ? s->name : ""; }

// --- the shipped ones ----------------------------------------------------------

static struct usyntax **g_all;
static int g_nall, g_all_cap, g_read;

static void read_all(void) {
    g_read = 1;
    DIR *dir = opendir(SYNTAX_DIR);
    if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir))) {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || strcmp(dot, ".syntax")) continue;
        char *path = NULL, err[64];
        uint8_t *buf = NULL;
        size_t got = 0;
        if (asprintf(&path, SYNTAX_DIR "/%s", e->d_name) < 0) break;
        if (ufile_slurp(path, 0, &buf, &got) == UFILE_OK) {
            struct usyntax *s = usyntax_parse((const char *)buf, (int)got, err, sizeof err);
            if (!s) ulogf("syntax: %s: %s\n", path, err);
            else if (UGROW(g_all, g_all_cap, g_nall + 1)) g_all[g_nall++] = s;
            else usyntax_free(s);
        }
        free(buf);
        free(path);
    }
    closedir(dir);
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

// `name` is `want`, or ends in it when that is an ending; case aside.
static int is_for(const char *name, const char *want) {
    size_t n = strlen(name), w = strlen(want);
    if (n < w || (want[0] != '.' && n != w)) return 0;
    for (size_t i = 0; i < w; i++) if (lower(name[n - w + i]) != lower(want[i])) return 0;
    return 1;
}

const struct usyntax *usyntax_for(const char *path) {
    if (!path || !path[0]) return NULL;
    if (!g_read) read_all();
    const char *slash = strrchr(path, '/'), *name = slash ? slash + 1 : path;
    for (int i = 0; i < g_nall; i++)
        for (int k = 0; k < g_all[i]->nfiles; k++)
            if (is_for(name, g_all[i]->files[k])) return g_all[i];
    return NULL;
}

// --- scanning a line -------------------------------------------------------------

// Bytes past ASCII are letters: a UTF-8 word is one word, never cut.
static int in_word(const struct usyntax *s, char c) {
    unsigned char u = (unsigned char)c;
    if (u >= 0x80 || (u >= '0' && u <= '9') || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z')) return 1;
    return s->chars && c && strchr(s->chars, c) != NULL;
}

static int blank(char c) { return c == ' ' || c == '\t' || c == '\r'; }

static int here(const char *buf, int at, int end, const char *tok, int n) {
    return end - at >= n && !memcmp(buf + at, tok, (size_t)n);
}

// Where the span closes, past its closing token, searching from `at`; -1.
static int span_end(const struct rule *r, const char *buf, int at, int end, int body) {
    if (r->flags & F_MULTI && r->flags & F_FIRST && body == at) {
        // A fence closes only at the start of a line.
        while (at < end && blank(buf[at])) at++;
        return here(buf, at, end, r->close, r->nclose) ? end : -1;
    }
    for (int i = at; i + r->nclose <= end; i++) {
        if (r->flags & F_ESCAPE && buf[i] == '\\') { i++; continue; }
        if (!here(buf, i, end, r->close, r->nclose)) {
            if (r->flags & F_ONCE && here(buf, i, end, r->open, r->nopen)) return -1;
            continue;
        }
        if (r->flags & F_TIGHT && (i == at || blank(buf[i - 1]))) continue;
        return i + r->nclose;
    }
    return -1;
}

void usyntax_begin(struct usyn_scan *sc, int start, int end, int state) {
    *sc = (struct usyn_scan){ .pos = start, .start = start, .end = end, .state = state, .first = 1 };
}

// Rule `r` at sc->pos: the style, and *to past the piece; -1 when it does not fit.
static int try_rule(const struct usyntax *s, int ri, const char *buf, struct usyn_scan *sc, int *to) {
    const struct rule *r = &s->rules[ri];
    int at = sc->pos, end = sc->end, after = at + r->nopen;
    if (r->flags & F_FIRST && !sc->first) return -1;
    if (r->kind == R_UPTO) {
        for (int i = at + 1; i + r->nopen <= end; i++)
            if (here(buf, i, end, r->open, r->nopen)) { *to = i; return r->style; }
        return -1;
    }
    if (!here(buf, at, end, r->open, r->nopen)) return -1;
    if (r->flags & F_EDGE && at > sc->start && in_word(s, buf[at - 1])) return -1;
    switch (r->kind) {
    case R_TOKEN:
        *to = after;
        return r->style;
    case R_WORD:
        while (after < end && blank(buf[after])) after++;   // `#  define`
        while (after < end && in_word(s, buf[after])) after++;
        *to = after;
        return r->style;
    case R_LINE:
        *to = end;
        if (!(r->flags & F_MARK) || after >= end) return r->style;
        *to = after;
        sc->rest_to = end;
        sc->rest = r->style;
        return USYN_MARK;
    default: break;
    }
    if (r->flags & F_TIGHT && (after >= end || blank(buf[after]))) return -1;
    // A fence's own line is all fence: ```c names the language.
    int close = r->flags & F_MULTI && r->flags & F_FIRST ? -1 : span_end(r, buf, after, end, after - 1);
    if (close >= 0 && r->flags & F_EDGE && close < end && in_word(s, buf[close])) return -1;
    if (close < 0) {
        if (!(r->flags & (F_MULTI | F_OPEN))) return -1;
        if (r->flags & F_MULTI) sc->state = ri + 1;
        close = end;
    }
    *to = close;
    return r->style;
}

static int word_style(const struct usyntax *s, const char *w, int n) {
    int lo = 0, hi = s->nwords - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2, c = strncmp(w, s->words[m].s, (size_t)n);
        if (!c && s->words[m].s[n]) c = -1;
        if (!c) return s->words[m].style;
        if (c < 0) hi = m - 1; else lo = m + 1;
    }
    return USYN_TEXT;
}

int usyntax_next(const struct usyntax *s, const char *buf, struct usyn_scan *sc) {
    int at = sc->pos, end = sc->end, to = end;
    if (at >= end) return USYN_TEXT;
    if (sc->rest_to > at) {
        sc->pos = sc->rest_to;
        return sc->rest;
    }
    if (sc->end - sc->start > USYN_LINE_MAX) { sc->pos = end; return USYN_TEXT; }
    if (sc->state) {   // inside a span an earlier line opened
        const struct rule *r = &s->rules[sc->state - 1];
        int close = span_end(r, buf, at, end, at);
        if (close >= 0) sc->state = 0;
        sc->pos = close >= 0 ? close : end;
        sc->first = 0;
        return r->style;
    }
    if (blank(buf[at])) {
        while (at < end && blank(buf[at])) at++;
        sc->pos = at;
        return USYN_TEXT;
    }
    for (int i = 0; i < s->nrules; i++) {
        int style = try_rule(s, i, buf, sc, &to);
        if (style < 0) continue;
        sc->pos = to;
        sc->first = 0;
        return style;
    }
    sc->first = 0;
    if (!in_word(s, buf[at])) { sc->pos = at + 1; return USYN_TEXT; }
    to = at;
    int digit = buf[at] >= '0' && buf[at] <= '9';
    while (to < end && (in_word(s, buf[to]) || (digit && s->number && buf[to] == '.'))) to++;
    sc->pos = to;
    if (digit) return s->number;
    return word_style(s, buf + at, to - at);
}

int usyntax_line_state(const struct usyntax *s, const char *buf, int start, int end, int state) {
    struct usyn_scan sc;
    usyntax_begin(&sc, start, end, state);
    // An empty line still ends nothing: the state passes through.
    while (sc.pos < sc.end) usyntax_next(s, buf, &sc);
    return sc.state;
}
