// sed's script, read into commands. See sed.h.
//
// WHAT IS READ AS GNU READS IT, because scripts depend on it: `a text` on
// one line, `}` right after a command, `s` and `y` with any delimiter, the
// delimiter as itself inside a bracket (`s/[/]/x/`), and \t, \x41, \o101,
// \d065 and \cA anywhere in a pattern, a replacement or a text.
#include "sed.h"
#include <stdlib.h>
#include <string.h>
#include "base/ugrow.h"
#include "base/uutf8.h"

static const char *g_start, *g_p, *g_end;
static struct script *g_s;

static __attribute__((noreturn)) void bad(const char *what) {
    int line = 1, col = 1;
    for (const char *p = g_start; p < g_p && p < g_end; p++) {
        if (*p == '\n') { line++; col = 1; }
        else col++;
    }
    die(SED_BAD_SCRIPT, "script line %d, character %d: %s", line, col > 1 ? col - 1 : col, what);
}

static int peek(void) { return g_p < g_end ? (unsigned char)*g_p : -1; }
static int next(void) { return g_p < g_end ? (unsigned char)*g_p++ : -1; }
static int is_blank(int c) { return c == ' ' || c == '\t'; }
static int is_digit(int c) { return c >= '0' && c <= '9'; }
static void blanks(void) { while (is_blank(peek())) g_p++; }
static void add(struct k_text *t, char c) { k_append_n(t, &c, 1); }

static char *taken(struct k_text *t, size_t *len) {
    if (len) *len = t->len;
    return must(uappend_take(t));
}

static unsigned long number(void) {
    unsigned long v = 0;
    while (is_digit(peek())) {
        if (__builtin_mul_overflow(v, 10ul, &v) || __builtin_add_overflow(v, (unsigned long)(peek() - '0'), &v))
            bad("the number is too large");
        g_p++;
    }
    return v;
}

static int digit_in(int c, int base) {
    int v = is_digit(c) ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
    return v < base ? v : -1;
}

// The character an escape names, `p` at the letter after the backslash and
// left past what was used; -1 when it names none.
static int escape(const char **p, const char *end) {
    const char *s = *p;
    if (s >= end) return -1;
    int base = 0, most = 0;
    switch (*s) {
    case 'a': *p = s + 1; return '\a';
    case 'f': *p = s + 1; return '\f';
    case 'n': *p = s + 1; return '\n';
    case 'r': *p = s + 1; return '\r';
    case 't': *p = s + 1; return '\t';
    case 'v': *p = s + 1; return '\v';
    case 'x': base = 16; most = 2; break;
    case 'o': base = 8;  most = 3; break;
    case 'd': base = 10; most = 3; break;
    case 'c':
        if (s + 1 >= end || s[1] < '@' || s[1] > 'z') return -1;
        *p = s + 2;
        return (s[1] >= 'a' ? s[1] - 32 : s[1]) ^ 0x40;
    default: return -1;
    }
    int v = 0, n = 0, d;
    for (s++; s < end && n < most && (d = digit_in(*s, base)) >= 0; s++, n++) v = v * base + d;
    if (!n) return -1;
    *p = s;
    return v & 0xFF;
}

// --- regular expressions -------------------------------------------------------

// Past a bracket expression, `p` just after its '['; NULL when it never ends.
static const char *past_bracket(const char *p, const char *end) {
    if (p < end && *p == '^') p++;
    if (p < end && *p == ']') p++;
    while (p < end && *p != ']') {
        if (*p == '[' && p + 1 < end && (p[1] == ':' || p[1] == '.' || p[1] == '=')) {
            char kind = p[1];
            for (p += 2; p + 1 < end && !(p[0] == kind && p[1] == ']'); p++) {}
            if (p + 1 >= end) return 0;
            p += 2;
        } else {
            p++;
        }
    }
    return p < end ? p + 1 : 0;
}

// A bracket copied with its escapes resolved; any other backslash in one is
// an ordinary character.
static void copy_bracket(struct k_text *t, const char *p, const char *end) {
    while (p < end) {
        if (*p == '\\' && p + 1 < end && p[1] == '\\') {   // the second begins no escape
            k_append_n(t, p, 2);
            p += 2;
            continue;
        }
        if (*p == '\\' && p + 1 < end) {
            const char *q = p + 1;
            int c = escape(&q, end);
            if (c > 0) { add(t, (char)c); p = q; continue; }
        }
        add(t, *p++);
    }
}

// The pattern up to `delim`, as regcomp() takes it: `\DELIM` is DELIM, and
// an escape that names an operator's character is that character.
static char *pattern(int delim) {
    struct k_text t;
    uappend_grow(&t);
    for (;;) {
        int c = next();
        if (c < 0) { uappend_free(&t); return 0; }
        if (c == delim) return taken(&t, 0);
        if (c == '[') {
            const char *after = past_bracket(g_p, g_end);
            if (!after) { g_p = g_end; uappend_free(&t); return 0; }
            add(&t, '[');
            copy_bracket(&t, g_p, after);
            g_p = after;
            continue;
        }
        if (c != '\\' || g_p >= g_end) { add(&t, (char)c); continue; }
        if (peek() == delim) { add(&t, (char)next()); continue; }
        const char *q = g_p;
        int named = strchr("xodca", *q) ? escape(&q, g_end) : -1;
        if (named < 0) {
            add(&t, '\\');
            add(&t, (char)next());
            continue;
        }
        if (named == 0) bad("a pattern cannot hold a NUL");
        g_p = q;
        if (strchr(g_set.ere ? "\\.[]*^$+?(){}|" : "\\.[]*^$", named)) add(&t, '\\');
        add(&t, (char)named);
    }
}

// NULL for the empty pattern: the last one used, whichever that is when it runs.
static struct rx *compile(char *text, int cflags) {
    if (!*text) {
        if (cflags) bad("I and M need a pattern of their own; the empty one is the last one used");
        free(text);
        return 0;
    }
    struct rx *r = must(malloc(sizeof *r));
    int rc = regcomp(&r->re, text, cflags | (g_set.ere ? REG_EXTENDED : 0));
    if (rc) {
        char why[96];
        regerror(rc, &r->re, why, sizeof why);
        die(SED_BAD_SCRIPT, "%s: %s", text, why);
    }
    r->text = text;
    return r;
}

// --- addresses -----------------------------------------------------------------

static int address(struct addr *a, int second) {
    int c = peek();
    memset(a, 0, sizeof *a);
    if (is_digit(c)) {
        a->kind = A_LINE;
        a->n = number();
        if (!second && peek() == '~') {
            g_p++;
            a->kind = A_STEP;
            a->step = number();
            if (!a->step) a->kind = A_LINE;
        }
        return 1;
    }
    if (second && (c == '+' || c == '~')) {
        g_p++;
        if (!is_digit(peek())) bad("a number was expected");
        a->kind = c == '+' ? A_PLUS : A_MULT;
        a->n = number();
        return 1;
    }
    if (c == '$') { g_p++; a->kind = A_LAST; return 1; }
    if (c != '/' && c != '\\') return 0;
    g_p++;
    int delim = c == '\\' ? next() : '/';
    if (delim < 0 || delim == '\n' || delim == '\\') bad("a delimiter was expected after \\");
    char *text = pattern(delim);
    if (!text) bad("the address's pattern does not end");
    int cflags = 0;
    for (;; g_p++) {
        if (peek() == 'I') cflags |= REG_ICASE;
        else if (peek() == 'M') cflags |= REG_NEWLINE;
        else break;
    }
    a->kind = A_RE;
    a->rx = compile(text, cflags);
    return 1;
}

static void addresses(struct cmd *c) {
    if (!address(&c->a1, 0)) return;
    blanks();
    if (peek() == ',') {
        g_p++;
        blanks();
        if (!address(&c->a2, 1)) bad("a second address was expected after the comma");
    }
    if (c->a1.kind == A_LINE && c->a1.n == 0) {
        if (c->a2.kind != A_RE) bad("line 0 is only for 0,/PATTERN/");
        c->a1.kind = A_ZERO;
    }
}

// --- the commands' arguments -----------------------------------------------------

static void end_of_command(void) {
    blanks();
    int c = peek();
    if (c < 0 || c == '}' || c == '#') return;
    if (c != ';' && c != '\n') { g_p++; bad("extra characters after the command"); }
    g_p++;
}

// a, i and c: from after a backslash and newline, or the rest of the line. A
// backslash keeps the newline or the blanks after it.
static void text_argument(struct cmd *c) {
    blanks();
    if (peek() < 0) bad("the text is missing");
    int line = 0;        // `a\` and a newline: a line of text follows, if an empty one
    if (peek() == '\\') {
        g_p++;
        const char *q = g_p;
        while (q < g_end && is_blank(*q)) q++;
        line = q < g_end && *q == '\n';
        if (q >= g_end || line) g_p = q + line;
    }
    struct k_text t;
    uappend_grow(&t);
    int any = line || g_p < g_end, ch;
    while ((ch = next()) >= 0 && ch != '\n') {
        if (ch == '\\') {
            const char *q = g_p;
            int named = escape(&q, g_end);
            if (named >= 0) { g_p = q; ch = named; }
            else if ((ch = next()) < 0) break;
        }
        add(&t, (char)ch);
    }
    if (any) add(&t, '\n');
    c->text = taken(&t, &c->len);
}

static void name_argument(struct cmd *c, const char *missing) {
    blanks();
    struct k_text t;
    uappend_grow(&t);
    for (int ch; (ch = next()) >= 0 && ch != '\n';) add(&t, (char)ch);
    c->text = taken(&t, &c->len);
    if (!c->len) bad(missing);
}

// A label ends at a blank or `;`; one that is jumped to also before a `}`.
static void label_argument(struct cmd *c) {
    blanks();
    struct k_text t;
    uappend_grow(&t);
    for (int ch; (ch = peek()) >= 0 && ch != '\n' && ch != ';' && !is_blank(ch) && (ch != '}' || c->name == ':'); g_p++)
        add(&t, (char)ch);
    c->text = taken(&t, &c->len);
}

static struct part *new_part(struct subst *s, int kind) {
    if (!UGROW(s->part, s->cap, s->nparts + 1)) die(SED_IO, "out of memory");
    struct part *p = &s->part[s->nparts++];
    memset(p, 0, sizeof *p);
    p->kind = kind;
    return p;
}

static void end_text(struct subst *s, struct k_text *t) {
    if (!t->len) return;
    struct part *p = new_part(s, P_TEXT);
    p->text = taken(t, &p->len);
    uappend_grow(t);
}

static void replacement(struct subst *s, int delim) {
    struct k_text t;
    uappend_grow(&t);
    for (;;) {
        int c = next();
        if (c < 0 || c == '\n') bad("the s command does not end");
        if (c == delim) break;
        if (c == '&') { end_text(s, &t); new_part(s, P_GROUP); continue; }
        if (c != '\\') { add(&t, (char)c); continue; }
        c = peek();
        if (c < 0) bad("the s command does not end");
        if (c != delim && is_digit(c)) {
            end_text(s, &t);
            new_part(s, P_GROUP)->group = c - '0';
            if (c - '0' > s->most) s->most = c - '0';
            g_p++;
        } else if (c != delim && c && strchr("ULEul", c)) {
            end_text(s, &t);
            new_part(s, P_CASE)->how = (char)c;
            g_p++;
        } else {
            const char *q = g_p;
            int named = c == delim ? -1 : escape(&q, g_end);
            if (named >= 0) { g_p = q; c = named; }
            else g_p++;
            add(&t, (char)c);
        }
    }
    end_text(s, &t);
    uappend_free(&t);
}

static int delimiter(void) {
    int d = next();
    if (d < 0 || d == '\n' || d == '\\') bad("a delimiter was expected");
    return d;
}

static void s_command(struct cmd *c) {
    struct subst *s = c->s = must(calloc(1, sizeof *s));
    int delim = delimiter();
    char *text = pattern(delim);
    if (!text) bad("the s command does not end");
    replacement(s, delim);
    int cflags = 0;
    for (;;) {
        int f = peek();
        if (f == 'g') s->global = 1;
        else if (f == 'p') s->print = 1;
        else if (f == 'i' || f == 'I') cflags |= REG_ICASE;
        else if (f == 'm' || f == 'M') cflags |= REG_NEWLINE;
        else if (f == 'e') { g_p++; bad("s///e, which runs a program, is not supported"); }
        else if (is_digit(f)) {
            if (s->nth) { g_p++; bad("more than one number after the s command"); }
            s->nth = number();
            if (!s->nth) bad("the number after the s command cannot be 0");
            continue;
        } else if (f == 'w') {
            g_p++;
            name_argument(c, "the file's name is missing after w");
            s->to = out_named(c->text);
            break;
        } else {
            end_of_command();
            break;
        }
        g_p++;
    }
    if (!s->nth) s->nth = 1;
    s->rx = compile(text, cflags);
    if (s->rx && (size_t)s->most > s->rx->re.re_nsub) {
        char why[64];
        snprintf(why, sizeof why, "\\%d in the replacement, and the pattern has no group %d", s->most, s->most);
        bad(why);
    }
}

// One side of `y`, unescaped into characters.
static char *y_side(int delim, size_t *len) {
    struct k_text t;
    uappend_grow(&t);
    for (;;) {
        int c = next();
        if (c < 0) bad("the y command does not end");
        if (c == delim) return taken(&t, len);
        if (c == '\\') {
            const char *q = g_p;
            int named = peek() == delim ? -1 : escape(&q, g_end);
            if (named >= 0) { g_p = q; c = named; }
            else if (peek() == delim || peek() == '\\') c = next();
        }
        add(&t, (char)c);
    }
}

static void y_command(struct cmd *c) {
    int delim = delimiter(), cap = 0;
    size_t nf, nt, i = 0, j = 0;
    char *from = y_side(delim, &nf), *to = y_side(delim, &nt);
    while (i < nf && j < nt) {
        if (!UGROW(c->y, cap, c->ny + 1)) die(SED_IO, "out of memory");
        struct pair *p = &c->y[c->ny++];
        uutf8_decode(from + i, (int)(nf - i), &p->nfrom);
        uutf8_decode(to + j, (int)(nt - j), &p->nto);
        memcpy(p->from, from + i, (size_t)p->nfrom);
        memcpy(p->to, to + j, (size_t)p->nto);
        i += (size_t)p->nfrom;
        j += (size_t)p->nto;
    }
    if (i < nf || j < nt) bad("y's two sides have different lengths");
    free(from);
    free(to);
    end_of_command();
}

static long optional_number(long unset) {
    blanks();
    return is_digit(peek()) ? (long)number() : unset;
}

// --- the script ----------------------------------------------------------------

// dispatch-ok: sed's commands are a closed set of letters, POSIX's and GNU's
static void arguments(struct cmd *c) {
    switch (c->name) {
    case '=': case 'd': case 'D': case 'F': case 'g': case 'G': case 'h': case 'H':
    case 'n': case 'N': case 'p': case 'P': case 'x': case 'z':
        end_of_command();
        break;
    case 'a': case 'i': case 'c':
        text_argument(c);
        break;
    case ':':
        if (c->a1.kind) bad("a label takes no address");
        label_argument(c);
        if (!c->len) bad("the label's name is missing");
        end_of_command();
        break;
    case 'b': case 't': case 'T':
        label_argument(c);
        end_of_command();
        break;
    case 'r': case 'R': case 'w': case 'W':
        name_argument(c, "the file's name is missing");
        if (c->name == 'w' || c->name == 'W') c->out = out_named(c->text);
        break;
    case 'q': case 'Q':
        if (c->a2.kind) bad("this command takes one address at most");
        c->num = optional_number(0);
        end_of_command();
        break;
    case 'l':
        c->num = optional_number(-1);
        end_of_command();
        break;
    case 's': s_command(c); break;
    case 'y': y_command(c); break;
    case 'e': bad("e, which runs a program, is not supported");
    default: {
        char why[40];
        snprintf(why, sizeof why, "unknown command: '%c'", c->name);
        bad(why);
    }
    }
}

static int find_label(const char *name) {
    for (int i = 0; i < g_s->n; i++)
        if (g_s->c[i].name == ':' && !strcmp(g_s->c[i].text, name)) return i;
    return -1;
}

void script_parse(struct script *s, const char *text, size_t len) {
    g_s = s;
    g_start = g_p = text;
    g_end = text + len;
    if (len >= 2 && text[0] == '#' && text[1] == 'n' && (len == 2 || text[2] == '\n')) g_set.quiet = 1;

    int *open = 0, nopen = 0, open_cap = 0;   // the `{`s not closed yet
    for (;;) {
        while (peek() == ';' || peek() == '\n' || is_blank(peek())) g_p++;
        if (peek() < 0) break;
        if (peek() == '#') {
            while (peek() >= 0 && peek() != '\n') g_p++;
            continue;
        }
        if (!UGROW(s->c, s->cap, s->n + 1)) die(SED_IO, "out of memory");
        struct cmd *c = &s->c[s->n];
        memset(c, 0, sizeof *c);
        addresses(c);
        blanks();
        while (peek() == '!') { c->negate = 1; g_p++; blanks(); }
        int name = next();
        if (name < 0) bad("a command was expected");
        c->name = (char)name;
        if (name == '}') {
            if (c->a1.kind) bad("} takes no address");
            if (!nopen) bad("unexpected }");
            s->c[open[--nopen]].to = s->n;    // where a `{` not taken goes on
            end_of_command();
            continue;                         // and `}` itself is no command
        }
        if (name == '{') {
            if (!UGROW(open, open_cap, nopen + 1)) die(SED_IO, "out of memory");
            open[nopen++] = s->n;
        } else {
            arguments(c);
        }
        s->n++;
    }
    if (nopen) die(SED_BAD_SCRIPT, "a { has no }");
    free(open);

    for (int i = 0; i < s->n; i++) {
        struct cmd *c = &s->c[i];
        if (c->name != 'b' && c->name != 't' && c->name != 'T') continue;
        c->to = c->len ? find_label(c->text) : s->n;
        if (c->to < 0) die(SED_BAD_SCRIPT, "there is no label '%s' to jump to", c->text);
    }
}
