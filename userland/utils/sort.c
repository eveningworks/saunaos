// sort -- the lines of files, or of stdin, in order.
//
// The whole input is held in memory and merge-sorted (GNU sort spills to
// temporary files past its buffer; busybox and toybox do not). A MERGE
// SORT because libc's qsort() is not stable, and -s and every key's
// tie-break depend on equal lines keeping their input order.
//
// Order is BYTE order, GNU's under LC_ALL=C: UTF-8 bytes compare in code
// point order, so "Ä" sorts after "Z" rather than beside "A".
//
// Keys are GNU's: -k F[.C][OPTS][,F[.C][OPTS]], fields counted from 1,
// split by -t's character or, without -t, at each blank-to-nonblank
// change (a field then starts with its leading blanks, which -b skips).
#include "base/uargs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { K_NUM = 1, K_REV = 2, K_FOLD = 4, K_BLANK_START = 8, K_BLANK_END = 16, K_HUMAN = 32 };
#define K_ORDER (K_NUM | K_REV | K_FOLD | K_HUMAN)

struct key {
    int sf, sc;      // start field and char, 1-based
    int ef, ec;      // end field (0: the line's end) and char (0: the field's end)
    unsigned flags;
};

struct line { const char *s; size_t n; };

static int o_num, o_rev, o_fold, o_blank, o_human, o_unique, o_stable, o_check, o_zero;
static const char *o_sep, *o_out;
static struct key *g_keys;
static int g_nkeys, g_capkeys;
static int g_tab = -1;   // -t's byte, or -1 for blank-separated fields
static unsigned g_flags; // the global ordering options, for keys that name none

static int parse_num(const char **p, int *out) {
    if (**p < '0' || **p > '9') return 0;
    long v = 0;
    while (**p >= '0' && **p <= '9') {
        v = v * 10 + (**p - '0');
        if (v > 1000000) return 0;
        (*p)++;
    }
    *out = (int)v;
    return 1;
}

static unsigned parse_key_flags(const char **p, int end) {
    unsigned f = 0;
    for (;; (*p)++) {
        switch (**p) {
        case 'n': f |= K_NUM; break;
        case 'r': f |= K_REV; break;
        case 'f': f |= K_FOLD; break;
        case 'h': f |= K_HUMAN; break;
        case 'b': f |= end ? K_BLANK_END : K_BLANK_START; break;
        default: return f;
        }
    }
}

// -k's value, each time it is given: keys compare in the order named.
static int add_key(const char *v) {
    struct key k = { 0, 1, 0, 0, 0 };
    const char *p = v;
    if (!parse_num(&p, &k.sf) || k.sf < 1) return 1;
    if (*p == '.' && (p++, !parse_num(&p, &k.sc) || k.sc < 1)) return 1;
    k.flags = parse_key_flags(&p, 0);
    if (*p == ',') {
        p++;
        if (!parse_num(&p, &k.ef) || k.ef < 1) return 1;
        if (*p == '.' && (p++, !parse_num(&p, &k.ec))) return 1;
        k.flags |= parse_key_flags(&p, 1);
    }
    if (*p) return 1;
    if (g_nkeys == g_capkeys) {
        int cap = g_capkeys ? g_capkeys * 2 : 4;
        struct key *n = realloc(g_keys, (size_t)cap * sizeof *n);
        if (!n) return 1;
        g_keys = n;
        g_capkeys = cap;
    }
    g_keys[g_nkeys++] = k;
    return 0;
}

static const struct uargs_opt OPTS[] = {
    { "numeric-sort", 'n', 0, "compare by the number a key starts with", &o_num, 0, 0 },
    { "human-numeric-sort", 'h', 0, "compare numbers with a unit: 2K < 1M < 1G", &o_human, 0, 0 },
    { "ignore-case", 'f', 0, "fold lower case to upper case (ASCII)", &o_fold, 0, 0 },
    { "ignore-leading-blanks", 'b', 0, "skip blanks at the start of each key", &o_blank, 0, 0 },
    { "reverse", 'r', 0, "reverse the order", &o_rev, 0, 0 },
    { "key", 'k', "KEYDEF", "sort by a key, F[.C][OPTS][,F[.C][OPTS]]; may be repeated", 0, 0, add_key },
    { "field-separator", 't', "SEP", "fields are separated by SEP, not by blanks", 0, &o_sep, 0 },
    { "unique", 'u', 0, "print only the first of lines whose keys are equal", &o_unique, 0, 0 },
    { "stable", 's', 0, "keep equal lines in input order (no whole-line tie-break)", &o_stable, 0, 0 },
    { "check", 'c', 0, "only check the input is sorted; report the first line out of order", &o_check, 0, 0 },
    { "output", 'o', "FILE", "write to FILE, which may be one of the inputs", 0, &o_out, 0 },
    { "zero-terminated", 'z', 0, "lines end with NUL, not newline", &o_zero, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "sort",
    .usage = "[OPTION]... [FILE]...",
    .summary = "Write the lines of each FILE, or of standard input, in order. With no\n"
               "FILE, or when FILE is -, read standard input.",
    .opts = OPTS,
    .notes = "KEYDEF is F[.C][OPTS][,F[.C][OPTS]]: a start field F and character C, and an\n"
             "optional end (the line's end when absent; C 0 or absent: the field's end).\n"
             "OPTS are any of b f h n r, which then replace the global ones for that key.\n"
             "Lines compare in byte order. Exit status: 0, 1 when -c finds disorder, 2 on error.",
};

static int is_blank(char c) { return c == ' ' || c == '\t'; }

// The start of field `f` (1-based): past f-1 fields.
static const char *skip_fields(const char *p, const char *lim, int f) {
    while (p < lim && --f > 0) {
        if (g_tab >= 0) {
            while (p < lim && *p != (char)g_tab) p++;
            if (p < lim) p++;
        } else {
            while (p < lim && is_blank(*p)) p++;
            while (p < lim && !is_blank(*p)) p++;
        }
    }
    return p;
}

static void key_slice(const struct key *k, const struct line *l, const char **b, const char **e) {
    const char *lim = l->s + l->n;
    const char *p = skip_fields(l->s, lim, k->sf);
    if (k->flags & K_BLANK_START) while (p < lim && is_blank(*p)) p++;
    p = (size_t)(lim - p) > (size_t)(k->sc - 1) ? p + k->sc - 1 : lim;
    const char *q = lim;
    if (k->ef) {
        q = skip_fields(l->s, lim, k->ef);
        if (k->ec == 0) {
            if (g_tab >= 0) {
                while (q < lim && *q != (char)g_tab) q++;
            } else {
                while (q < lim && is_blank(*q)) q++;
                while (q < lim && !is_blank(*q)) q++;
            }
        } else {
            if (k->flags & K_BLANK_END) while (q < lim && is_blank(*q)) q++;
            q = (size_t)(lim - q) > (size_t)k->ec ? q + k->ec : lim;
        }
    }
    *b = p;
    *e = q < p ? p : q;
}

// A number as -n reads it: blanks, an optional '-', digits, an optional
// fraction. Text that is no number reads as zero.
struct num { int neg; const char *i, *ie, *f, *fe; };

static const char *read_num(const char *p, const char *e, struct num *n) {
    while (p < e && is_blank(*p)) p++;
    n->neg = 0;
    if (p < e && *p == '-') { n->neg = 1; p++; }
    while (p < e && *p == '0') p++;
    n->i = p;
    while (p < e && *p >= '0' && *p <= '9') p++;
    n->ie = p;
    n->f = n->fe = p;
    if (p < e && *p == '.') {
        n->f = ++p;
        while (p < e && *p >= '0' && *p <= '9') p++;
        n->fe = p;
        while (n->fe > n->f && n->fe[-1] == '0') n->fe--;
    }
    if (n->i == n->ie && n->f == n->fe) n->neg = 0;   // -0 is 0
    return p;
}

static int mag_cmp(const struct num *a, const struct num *b) {
    long la = a->ie - a->i, lb = b->ie - b->i;
    if (la != lb) return la < lb ? -1 : 1;
    int c = memcmp(a->i, b->i, (size_t)la);
    if (c) return c < 0 ? -1 : 1;
    for (const char *x = a->f, *y = b->f; x < a->fe || y < b->fe; x++, y++) {
        char cx = x < a->fe ? *x : '0', cy = y < b->fe ? *y : '0';
        if (cx != cy) return cx < cy ? -1 : 1;
    }
    return 0;
}

static int num_cmp(const char *ab, const char *ae, const char *bb, const char *be, int human) {
    struct num a, b;
    const char *pa = read_num(ab, ae, &a), *pb = read_num(bb, be, &b);
    if (a.neg != b.neg) return a.neg ? -1 : 1;
    int c = 0;
    if (human) {
        static const char units[] = "KMGTPE";
        const char *ua = pa < ae && *pa ? strchr(units, *pa == 'k' ? 'K' : *pa) : 0;
        const char *ub = pb < be && *pb ? strchr(units, *pb == 'k' ? 'K' : *pb) : 0;
        int ra = ua ? (int)(ua - units) + 1 : 0, rb = ub ? (int)(ub - units) + 1 : 0;
        if (a.i == a.ie && a.f == a.fe) ra = 0;
        if (b.i == b.ie && b.f == b.fe) rb = 0;
        if (ra != rb) c = ra < rb ? -1 : 1;
    }
    if (!c) c = mag_cmp(&a, &b);
    return a.neg ? -c : c;
}

static int up(unsigned char c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

static int text_cmp(const char *ab, const char *ae, const char *bb, const char *be, int fold) {
    size_t la = (size_t)(ae - ab), lb = (size_t)(be - bb), n = la < lb ? la : lb;
    if (fold) {
        for (size_t i = 0; i < n; i++) {
            int x = up((unsigned char)ab[i]), y = up((unsigned char)bb[i]);
            if (x != y) return x - y;
        }
    } else {
        int c = memcmp(ab, bb, n);
        if (c) return c;
    }
    return la < lb ? -1 : la > lb;
}

static int key_cmp(const struct key *k, const struct line *a, const struct line *b) {
    const char *ab, *ae, *bb, *be;
    key_slice(k, a, &ab, &ae);
    key_slice(k, b, &bb, &be);
    int c = k->flags & (K_NUM | K_HUMAN) ? num_cmp(ab, ae, bb, be, (k->flags & K_HUMAN) != 0)
                                         : text_cmp(ab, ae, bb, be, (k->flags & K_FOLD) != 0);
    return k->flags & K_REV ? -c : c;
}

// The keys only: what -u calls equal.
static int keys_cmp(const struct line *a, const struct line *b) {
    for (int i = 0; i < g_nkeys; i++) {
        int c = key_cmp(&g_keys[i], a, b);
        if (c) return c;
    }
    return 0;
}

// The keys, then GNU's last resort: the whole lines, byte by byte.
static int line_cmp(const struct line *a, const struct line *b) {
    int c = keys_cmp(a, b);
    if (c || o_stable || o_unique) return c;
    c = text_cmp(a->s, a->s + a->n, b->s, b->s + b->n, 0);
    return o_rev ? -c : c;
}

static void merge_sort(struct line *v, struct line *tmp, size_t n) {
    if (n < 2) return;
    size_t h = n / 2;
    merge_sort(v, tmp, h);
    merge_sort(v + h, tmp, n - h);
    if (line_cmp(&v[h - 1], &v[h]) <= 0) return;   // already in order: a sorted input costs n
    memcpy(tmp, v, h * sizeof *v);
    size_t i = 0, j = h, o = 0;
    while (i < h && j < n) v[o++] = line_cmp(&v[j], &tmp[i]) < 0 ? v[j++] : tmp[i++];
    while (i < h) v[o++] = tmp[i++];
}

static char *g_buf;
static size_t g_len, g_cap;

static int read_all(FILE *f) {
    for (;;) {
        if (g_cap - g_len < 4096) {
            size_t cap = g_cap ? g_cap * 2 : 65536;
            char *n = realloc(g_buf, cap);
            if (!n) { errno = ENOMEM; return -1; }
            g_buf = n;
            g_cap = cap;
        }
        size_t r = fread(g_buf + g_len, 1, g_cap - g_len, f);
        g_len += r;
        if (r == 0) return ferror(f) ? -1 : 0;
    }
}

static void fail(const char *subject) {
    fprintf(stderr, "sort: %s: %s\n", subject, strerror(errno));
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    char delim = o_zero ? '\0' : '\n';
    if (o_sep) {
        if (!strcmp(o_sep, "\\t")) g_tab = '\t';
        else if (!strcmp(o_sep, "\\0")) g_tab = '\0';
        else if (strlen(o_sep) == 1) g_tab = (unsigned char)o_sep[0];
        else return uargs_error(&PROG, "the separator must be one character: '%s'", o_sep);
    }
    g_flags = (o_num ? K_NUM : 0) | (o_rev ? K_REV : 0) | (o_fold ? K_FOLD : 0) |
              (o_human ? K_HUMAN : 0) | (o_blank ? K_BLANK_START | K_BLANK_END : 0);
    for (int i = 0; i < g_nkeys; i++) {
        struct key *k = &g_keys[i];
        if (!(k->flags & (K_ORDER | K_BLANK_START | K_BLANK_END))) k->flags = g_flags;
    }
    if (!g_nkeys) {   // the whole line is the one key
        if (add_key("1")) { errno = ENOMEM; fail("memory"); return 2; }
        g_keys[0].flags = g_flags;
    }

    // Every input is read before -o opens its file, so `sort -o f f` works.
    int nin = a.argc ? a.argc : 1;
    for (int i = 0; i < nin; i++) {
        const char *name = a.argc ? a.argv[i] : "-";
        FILE *f = strcmp(name, "-") ? fopen(name, "r") : stdin;
        if (!f || read_all(f) < 0) {
            fail(name);
            return 2;
        }
        if (f != stdin) fclose(f);
        if (g_len && g_buf[g_len - 1] != delim && i + 1 < nin) {
            g_buf[g_len++] = delim;   // read_all() returns with room to spare
        }
    }

    size_t n = 0, cap = 0;
    struct line *v = 0;
    for (size_t p = 0; p < g_len;) {
        const char *s = g_buf + p, *e = memchr(s, delim, g_len - p);
        size_t len = e ? (size_t)(e - s) : g_len - p;
        if (n == cap) {
            cap = cap ? cap * 2 : 1024;
            struct line *nv = realloc(v, cap * sizeof *nv);
            if (!nv) { errno = ENOMEM; fail("memory"); return 2; }
            v = nv;
        }
        v[n].s = s;
        v[n++].n = len;
        p += len + 1;
    }

    if (o_check) {
        for (size_t i = 1; i < n; i++) {
            int c = line_cmp(&v[i - 1], &v[i]);
            if (c > 0 || (o_unique && c == 0)) {
                fprintf(stderr, "sort: %s:%zu: disorder: %.*s\n", a.argc ? a.argv[0] : "-",
                        i + 1, (int)v[i].n, v[i].s);
                return 1;
            }
        }
        return 0;
    }

    struct line *tmp = n ? malloc((n / 2 + 1) * sizeof *tmp) : 0;
    if (n && !tmp) { errno = ENOMEM; fail("memory"); return 2; }
    merge_sort(v, tmp, n);

    FILE *out = stdout;
    if (o_out && strcmp(o_out, "-") && !(out = fopen(o_out, "w"))) {
        fail(o_out);
        return 2;
    }
    for (size_t i = 0; i < n; i++) {
        if (o_unique && i && keys_cmp(&v[i - 1], &v[i]) == 0) continue;
        fwrite(v[i].s, 1, v[i].n, out);
        putc(delim, out);
    }
    if (fflush(out) || ferror(out)) {
        fail(o_out ? o_out : "standard output");
        return 2;
    }
    if (out != stdout) fclose(out);
    return 0;
}
