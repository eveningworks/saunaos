// The script run over the lines. See sed.h.
//
// Where POSIX and GNU part, this is GNU: `N` with no next line prints what
// it has, a range whose second line number is behind it is one line, and a
// missing newline at the end of the input stays missing.
#include "sed.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "base/ugrow.h"
#include "base/uutf8.h"

static struct k_text g_ps, g_hold, g_new;   // the pattern space, the hold space, s's result
// Did the space's text end in a newline when it was read? Only an input's
// last line may not have, and is then printed as it came: the commands that
// move text between the spaces carry it over.
static int g_chomped = 1, g_hold_chomped = 1;
static int g_replaced;                       // t's flag
static struct rx *g_last_rx;

static void put(struct k_text *t, const char *s, size_t n) {
    if (n && !k_append_n(t, s, n)) die(SED_IO, "out of memory");
}
static void swap(struct k_text *a, struct k_text *b) {
    struct k_text t = *a;
    *a = *b;
    *b = t;
}
static const char *text_of(const struct k_text *t) { return t->s ? t->s : ""; }

// --- what a, r and R leave for the end of the cycle -------------------------------

struct later { char kind; const char *text; size_t len; };
static struct later *g_later;
static int g_nlater, g_later_cap;

static void leave(char kind, const char *text, size_t len) {
    if (!UGROW(g_later, g_later_cap, g_nlater + 1)) die(SED_IO, "out of memory");
    g_later[g_nlater++] = (struct later){ kind, text, len };
}

// R's files stay open, a line taken from each at a time.
struct reader { const char *name; FILE *f; struct reader *next; };
static struct reader *g_readers;

static void queue_line_of(const char *name) {
    struct reader *r = g_readers;
    while (r && strcmp(r->name, name)) r = r->next;
    if (!r) {
        r = must(malloc(sizeof *r));
        *r = (struct reader){ name, strcmp(name, "/dev/stdin") ? fopen(name, "r") : stdin, g_readers };
        g_readers = r;
    }
    char *line = 0;
    size_t cap = 0;
    ssize_t n = r->f ? getdelim(&line, &cap, g_set.delim, r->f) : -1;
    if (n > 0) leave('R', line, (size_t)n);
    else free(line);
}

static void write_later(void) {
    static char buf[4096];
    if (g_nlater) out_text(g_out, "", 0);   // the newline the last line lacked comes first
    for (int i = 0; i < g_nlater; i++) {
        struct later *l = &g_later[i];
        if (l->kind != 'r') {
            out_text(g_out, l->text, l->len);
            if (l->kind == 'R') free((char *)l->text);
            continue;
        }
        // A file that is not there is nothing to add, POSIX says.
        FILE *f = strcmp(l->text, "/dev/stdin") ? fopen(l->text, "r") : stdin;
        size_t n;
        while (f && (n = fread(buf, 1, sizeof buf, f)) > 0) out_text(g_out, buf, n);
        if (f && f != stdin) fclose(f);
    }
    g_nlater = 0;
}

// --- lines ---------------------------------------------------------------------

// The next line, added to the pattern space. 0 when there is none.
static int read_line(void) {
    write_later();
    g_replaced = 0;
    return input_line(&g_ps, &g_chomped);
}

static void print_space(struct out *o) { out_write(o, text_of(&g_ps), g_ps.len, g_chomped); }

// --- addresses -----------------------------------------------------------------

static int search(struct rx *rx, regmatch_t *m, size_t nm, size_t from) {
    if (!rx) rx = g_last_rx;
    if (!rx) die(SED_BAD_SCRIPT, "an empty pattern, and no pattern has been used yet");
    g_last_rx = rx;
    m[0].rm_so = (regoff_t)from;
    m[0].rm_eo = (regoff_t)g_ps.len;
    int rc = regexec(&rx->re, text_of(&g_ps), nm, m, REG_STARTEND | (from ? REG_NOTBOL : 0));
    if (rc && rc != REG_NOMATCH) die(SED_IO, "out of memory");
    return rc == 0;
}

static int matches(const struct addr *a) {
    regmatch_t m[1];
    switch (a->kind) {
    case A_LINE: return g_line == a->n;
    case A_LAST: return input_is_last();
    case A_STEP: return g_line >= a->n && (g_line - a->n) % a->step == 0;
    case A_RE:   return search(a->rx, m, 1, 0);
    default:     return 0;
    }
}

static int in_range(struct cmd *c) {
    if (c->range == R_OPEN) {
        if (c->a2.kind == A_LAST) return 1;
        if (c->a2.kind == A_RE) {
            if (matches(&c->a2)) c->range = c->a1.kind == A_RE ? R_CLOSED : R_DONE;
            return 1;
        }
        if (g_line >= c->end) c->range = c->a1.kind == A_LINE ? R_DONE : R_CLOSED;
        // `n` can carry a line past the end. The range is over; after a count
        // of lines (+n, ~n) GNU takes this one with it, after a line number not.
        return g_line <= c->end || c->a2.kind != A_LINE;
    }
    // A line number opens its range from there on, once: `N` may have read
    // past the very line.
    if (c->a1.kind == A_LINE) {
        if (c->range == R_DONE || g_line < c->a1.n) return 0;
    } else if (!matches(&c->a1)) {
        return 0;
    }

    int first = c->a1.kind != A_LINE || g_line == c->a1.n;
    switch (c->a2.kind) {
    case A_LINE: c->end = c->a2.n; break;
    case A_PLUS: c->end = g_line + c->a2.n; break;
    case A_MULT: c->end = c->a2.n ? (g_line / c->a2.n + 1) * c->a2.n : g_line; break;   // 4,~4 is 4 to 8
    default:     c->range = R_OPEN; return 1;
    }
    if (g_line < c->end) { c->range = R_OPEN; return 1; }
    if (c->a1.kind == A_LINE) c->range = R_DONE;
    return first || g_line == c->end;
}

static int selected(struct cmd *c) {
    int yes = !c->a1.kind ? 1 : c->a2.kind ? in_range(c) : matches(&c->a1);
    return yes != c->negate;
}

// At the first line, and at each file's with -s and -i: every file is a
// stream of its own then, and nothing is carried over from the one before.
static void from_nothing(struct script *s) {
    for (int i = 0; i < s->n; i++) s->c[i].range = s->c[i].a1.kind == A_ZERO ? R_OPEN : R_CLOSED;
    g_hold.len = 0;
    g_hold_chomped = 1;
    for (struct reader *r = g_readers; r; r = r->next) if (r->f) rewind(r->f);
}

// --- s ---------------------------------------------------------------------------

// The case \U, \L, \u and \l left for what comes next.
struct casing { char run, once; };

static void put_cased(struct k_text *t, const char *s, size_t n, struct casing *k) {
    if (!k->run && !k->once) { put(t, s, n); return; }
    for (size_t i = 0; i < n;) {
        int len;
        uint32_t c = uutf8_decode(s + i, (int)(n - i), &len);
        char how = k->once ? k->once : k->run, b[4];
        k->once = 0;
        uint32_t to = how == 'U' || how == 'u' ? uutf8_toupper(c) : how ? uutf8_tolower(c) : c;
        if (to == c) put(t, s + i, (size_t)len);   // a byte that is no UTF-8 stays that byte
        else put(t, b, (size_t)uutf8_encode(to, b));
        i += (size_t)len;
    }
}

static void put_replacement(const struct subst *s, const regmatch_t *m) {
    struct casing k = { 0, 0 };
    for (int i = 0; i < s->nparts; i++) {
        const struct part *p = &s->part[i];
        if (p->kind == P_TEXT) put_cased(&g_new, p->text, p->len, &k);
        else if (p->kind == P_GROUP) {
            const regmatch_t *g = &m[p->group];
            if (g->rm_so >= 0) put_cased(&g_new, text_of(&g_ps) + g->rm_so, (size_t)(g->rm_eo - g->rm_so), &k);
        }
        else if (p->how == 'u' || p->how == 'l') k.once = p->how;
        else k.run = p->how == 'E' ? 0 : p->how;
    }
}

static int substitute(const struct subst *s) {
    size_t at = 0;                  // copied up to here
    size_t last_end = (size_t)-1;   // where the match before ended
    unsigned long count = 0;
    int did = 0;
    g_new.len = 0;
    while (at <= g_ps.len) {
        regmatch_t m[10];
        if (!search(s->rx, m, 10, at)) break;
        size_t so = (size_t)m[0].rm_so, eo = (size_t)m[0].rm_eo;
        put(&g_new, text_of(&g_ps) + at, so - at);
        at = eo;
        // Nothing, right where a match ended, is not another match.
        if (so != eo || so != last_end) {
            if (++count < s->nth) {
                put(&g_new, text_of(&g_ps) + so, eo - so);
            } else {
                put_replacement(s, m);
                did = 1;
                if (!s->global) break;
            }
        }
        last_end = eo;
        if (so == eo) {             // over a character, whole, to look again
            if (eo >= g_ps.len) break;
            int len;
            uutf8_decode(g_ps.s + eo, (int)(g_ps.len - eo), &len);
            put(&g_new, g_ps.s + eo, (size_t)len);
            at = eo + (size_t)len;
        }
    }
    if (!did) return 0;
    put(&g_new, text_of(&g_ps) + at, g_ps.len - at);
    swap(&g_ps, &g_new);
    return 1;
}

// --- the smaller commands ----------------------------------------------------------

static void translate(const struct cmd *c) {
    g_new.len = 0;
    for (size_t i = 0; i < g_ps.len;) {
        int len, k = 0;
        uutf8_decode(g_ps.s + i, (int)(g_ps.len - i), &len);
        while (k < c->ny && (c->y[k].nfrom != len || memcmp(c->y[k].from, g_ps.s + i, (size_t)len))) k++;
        if (k < c->ny) put(&g_new, c->y[k].to, (size_t)c->y[k].nto);
        else put(&g_new, g_ps.s + i, (size_t)len);
        i += (size_t)len;
    }
    swap(&g_ps, &g_new);
}

// l: every byte visible, folded with a `\` before `width` columns are full.
static void list(long width) {
    size_t col = 0;
    g_new.len = 0;
    for (size_t i = 0; i < g_ps.len; i++) {
        static const char NAMED[] = "\\\\\aa\bb\ff\nn\rr\tt\vv";
        unsigned char c = (unsigned char)g_ps.s[i];
        char b[8];
        const char *e = 0;
        for (const char *p = NAMED; *p && !e; p += 2) if ((unsigned char)*p == c) e = p;
        if (e) snprintf(b, sizeof b, "\\%c", e[1]);
        else if (c >= 32 && c < 127) snprintf(b, sizeof b, "%c", c);
        else snprintf(b, sizeof b, "\\%03o", c);
        size_t n = strlen(b);
        if (width > 1 && col + n > (size_t)width - 1) { put(&g_new, "\\", 1); put(&g_new, &g_set.delim, 1); col = 0; }
        put(&g_new, b, n);
        col += n;
    }
    put(&g_new, "$", 1);
    put(&g_new, &g_set.delim, 1);
    out_text(g_out, g_new.s, g_new.len);
}

static size_t first_line(void) {
    const char *nl = g_ps.len ? memchr(g_ps.s, g_set.delim, g_ps.len) : 0;
    return nl ? (size_t)(nl - g_ps.s) : g_ps.len;
}

static void print_first_line(struct out *o) {
    size_t n = first_line();
    out_write(o, text_of(&g_ps), n, n < g_ps.len || g_chomped);
}

// --- one cycle -----------------------------------------------------------------------

enum after { END_CYCLE, NO_PRINT, KEEP_SPACE, QUIT, QUIT_SILENT };

static enum after cycle(struct script *s, int *status) {
    for (int pc = 0; pc < s->n; pc++) {
        struct cmd *c = &s->c[pc];
        if (!selected(c)) {
            if (c->name == '{') pc = c->to - 1;
            continue;
        }
        // dispatch-ok: sed's commands are a closed set of letters, and most are a line
        switch (c->name) {
        case '{': case ':': break;
        case '=': {
            char b[24];
            int n = snprintf(b, sizeof b, "%lu", g_line);
            out_write(g_out, b, (size_t)n, 1);
            break;
        }
        case 'a': leave('a', c->text, c->len); break;
        case 'i': if (c->len) out_write(g_out, c->text, c->len - 1, 1); break;
        case 'c':
            // Over a range, once, at its end.
            if (c->len && (!c->a2.kind || c->negate || c->range != R_OPEN || (c->a2.kind == A_LAST && input_is_last())))
                out_write(g_out, c->text, c->len - 1, 1);
            return NO_PRINT;
        case 'b': pc = c->to - 1; break;
        case 't': if (g_replaced) { g_replaced = 0; pc = c->to - 1; } break;
        case 'T': if (!g_replaced) pc = c->to - 1; else g_replaced = 0; break;
        case 'd': return NO_PRINT;
        case 'D': {
            size_t n = first_line();
            if (n == g_ps.len) return NO_PRINT;
            g_new.len = 0;
            put(&g_new, g_ps.s + n + 1, g_ps.len - n - 1);
            swap(&g_ps, &g_new);
            return KEEP_SPACE;
        }
        case 'F': out_write(g_out, g_name, strlen(g_name), 1); break;
        case 'g': g_ps.len = 0; put(&g_ps, text_of(&g_hold), g_hold.len); g_chomped = g_hold_chomped; break;
        case 'G': put(&g_ps, &g_set.delim, 1); put(&g_ps, text_of(&g_hold), g_hold.len); g_chomped = g_hold_chomped; break;
        case 'h': g_hold.len = 0; put(&g_hold, text_of(&g_ps), g_ps.len); g_hold_chomped = g_chomped; break;
        case 'H': put(&g_hold, &g_set.delim, 1); put(&g_hold, text_of(&g_ps), g_ps.len); g_hold_chomped = g_chomped; break;
        case 'x': {
            int had = g_chomped;
            swap(&g_ps, &g_hold);
            g_chomped = g_hold_chomped;
            g_hold_chomped = had;
            break;
        }
        case 'l': list(c->num >= 0 ? c->num : g_set.width); break;
        case 'n':
            if (input_is_last()) return END_CYCLE;
            if (!g_set.quiet) print_space(g_out);
            g_ps.len = 0;
            if (!read_line()) return NO_PRINT;
            break;
        case 'N':
            if (input_is_last()) return END_CYCLE;
            put(&g_ps, &g_set.delim, 1);
            if (!read_line()) return NO_PRINT;
            break;
        case 'p': print_space(g_out); break;
        case 'P': print_first_line(g_out); break;
        case 'q': *status = (int)c->num; return QUIT;
        case 'Q': *status = (int)c->num; return QUIT_SILENT;
        case 'r': leave('r', c->text, c->len); break;
        case 'R': queue_line_of(c->text); break;
        case 's':
            if (!substitute(c->s)) break;
            g_replaced = 1;
            if (c->s->print) print_space(g_out);
            if (c->s->to) print_space(c->s->to);
            break;
        case 'w': print_space(c->out); break;
        case 'W': print_first_line(c->out); break;
        case 'y': translate(c); break;
        case 'z': g_ps.len = 0; break;
        }
    }
    return END_CYCLE;
}

int script_run(struct script *s) {
    uappend_grow(&g_ps);
    uappend_grow(&g_hold);
    uappend_grow(&g_new);
    from_nothing(s);
    int status = 0;
    unsigned long line = 0;
    enum after then = END_CYCLE;
    for (;;) {
        if (then != KEEP_SPACE) {
            g_ps.len = 0;
            if (!read_line()) break;
            if (g_line <= line) from_nothing(s);   // counted from 1 again: another file
        }
        then = cycle(s, &status);
        line = g_line;
        if ((then == END_CYCLE || then == QUIT) && !g_set.quiet) print_space(g_out);
        if (then == QUIT_SILENT) break;
        if (then == QUIT) out_text(g_out, "", 0);   // its last line gets a newline, as GNU's
        write_later();
        if (g_set.unbuffered) out_flush(g_out);
        if (then == QUIT) break;
    }
    return status;
}
