// cut -- chosen bytes, characters or fields of every line.
//
// -c COUNTS UTF-8 CHARACTERS, as POSIX asks and GNU cut does not (its -c
// is -b): `cut -c1-3` of "äiti" is "äit", not "ä" and half a character.
// -d may likewise be one UTF-8 character, not only one byte.
#include "base/uargs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int o_only, o_complement, o_zero;
static const char *o_bytes, *o_chars, *o_fields, *o_delim, *o_outdelim;

static const struct uargs_opt OPTS[] = {
    { "bytes", 'b', "LIST", "select these bytes", 0, &o_bytes, 0 },
    { "characters", 'c', "LIST", "select these characters", 0, &o_chars, 0 },
    { "fields", 'f', "LIST", "select these fields; a line with no delimiter is printed whole", 0, &o_fields, 0 },
    { "delimiter", 'd', "DELIM", "fields are separated by DELIM, one character (default TAB)", 0, &o_delim, 0 },
    { "only-delimited", 's', 0, "with -f, leave out lines that have no delimiter", &o_only, 0, 0 },
    { "complement", 0, 0, "select everything LIST does not", &o_complement, 0, 0 },
    { "output-delimiter", 0, "STRING", "join the selected parts with STRING", 0, &o_outdelim, 0 },
    { "zero-terminated", 'z', 0, "lines end with NUL, not newline", &o_zero, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "cut",
    .usage = "-b LIST [OPTION]... [FILE]...\n-c LIST [OPTION]... [FILE]...\n-f LIST [OPTION]... [FILE]...",
    .summary = "Write the selected parts of each line of each FILE, or of standard input.",
    .opts = OPTS,
    .notes = "LIST is ranges separated by commas, each N, N-M, N- or -M, counted from 1:\n"
             "  cut -d: -f1,6 /etc/passwd    cut -c-8    cut -f2- --output-delimiter=' '",
};

struct range { long lo, hi; };
static struct range *g_r;
static int g_nr;

static int by_lo(const void *a, const void *b) {
    const struct range *x = a, *y = b;
    return x->lo < y->lo ? -1 : x->lo > y->lo;
}

static int read_long(const char **p, long *v) {
    if (**p < '0' || **p > '9') return 0;
    *v = 0;
    while (**p >= '0' && **p <= '9') {
        if (*v > 100000000) return 0;
        *v = *v * 10 + (*(*p)++ - '0');
    }
    return 1;
}

static int parse_list(const char *s) {
    int cap = 0;
    for (const char *p = s;;) {
        struct range r = { 1, -1 };   // hi -1: to the end
        int lo = read_long(&p, &r.lo);
        if (*p == '-') {
            p++;
            if (!read_long(&p, &r.hi)) r.hi = -1;
            else if (!lo) r.lo = 1;
            if (!lo && r.hi == -1) return 0;   // a bare '-'
        } else if (lo) {
            r.hi = r.lo;
        } else {
            return 0;
        }
        if (r.lo < 1 || (r.hi != -1 && r.hi < r.lo)) return 0;
        if (g_nr == cap) {
            cap = cap ? cap * 2 : 8;
            struct range *n = realloc(g_r, (size_t)cap * sizeof *n);
            if (!n) return 0;
            g_r = n;
        }
        g_r[g_nr++] = r;
        if (*p == ',') { p++; continue; }
        if (*p) return 0;
        break;
    }
    qsort(g_r, (size_t)g_nr, sizeof *g_r, by_lo);
    return 1;
}

static int selected(long i) {
    int in = 0;
    for (int k = 0; k < g_nr && g_r[k].lo <= i; k++)
        if (g_r[k].hi == -1 || i <= g_r[k].hi) { in = 1; break; }
    return in != !!o_complement;
}

static size_t utf8_len(const char *s, size_t n) {
    size_t i = 1;
    while (i < n && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
    return i;
}

static const char *g_delim = "\t";
static size_t g_dlen = 1;

// -b and -c: each selected unit, the output delimiter only between runs
// that are not adjacent (GNU's rule).
static void cut_units(const char *s, size_t n, int chars, FILE *out) {
    long idx = 0, last = -1;
    for (size_t i = 0; i < n;) {
        size_t step = chars ? utf8_len(s + i, n - i) : 1;
        idx++;
        if (selected(idx)) {
            if (o_outdelim && last != -1 && last != idx - 1) fputs(o_outdelim, out);
            fwrite(s + i, 1, step, out);
            last = idx;
        }
        i += step;
    }
}

static const char *find_delim(const char *s, const char *e) {
    for (; s + g_dlen <= e; s++)
        if (!memcmp(s, g_delim, g_dlen)) return s;
    return 0;
}

// Returns 0 when -s drops the line.
static int cut_fields(const char *s, size_t n, FILE *out) {
    const char *e = s + n, *d = find_delim(s, e);
    if (!d) {
        if (o_only) return 0;
        fwrite(s, 1, n, out);
        return 1;
    }
    const char *join = o_outdelim ? o_outdelim : 0;
    long idx = 0;
    int any = 0;
    for (const char *p = s;;) {
        d = find_delim(p, e);
        const char *fe = d ? d : e;
        if (selected(++idx)) {
            if (any) {
                if (join) fputs(join, out);
                else fwrite(g_delim, 1, g_dlen, out);
            }
            fwrite(p, 1, (size_t)(fe - p), out);
            any = 1;
        }
        if (!d) break;
        p = d + g_dlen;
    }
    return 1;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    int modes = !!o_bytes + !!o_chars + !!o_fields;
    if (modes != 1) return uargs_error(&PROG, "give exactly one of -b, -c and -f");
    const char *list = o_bytes ? o_bytes : o_chars ? o_chars : o_fields;
    if (!parse_list(list)) return uargs_error(&PROG, "invalid list: '%s'", list);
    if (o_delim) {
        if (!o_fields) return uargs_error(&PROG, "-d needs -f");
        g_dlen = strlen(o_delim);
        if (!g_dlen || utf8_len(o_delim, g_dlen) != g_dlen)
            return uargs_error(&PROG, "the delimiter must be one character: '%s'", o_delim);
        g_delim = o_delim;
    }
    if (o_only && !o_fields) return uargs_error(&PROG, "-s needs -f");
    char delim = o_zero ? '\0' : '\n';

    int failed = 0, nin = a.argc ? a.argc : 1;
    char *line = 0;
    size_t cap = 0;
    for (int i = 0; i < nin; i++) {
        const char *name = a.argc ? a.argv[i] : "-";
        FILE *f = strcmp(name, "-") ? fopen(name, "r") : stdin;
        if (!f) {
            fprintf(stderr, "cut: %s: %s\n", name, strerror(errno));
            failed = 1;
            continue;
        }
        ssize_t n;
        while ((n = getdelim(&line, &cap, delim, f)) >= 0) {
            if (n > 0 && line[n - 1] == delim) n--;
            int keep = 1;
            if (o_fields) keep = cut_fields(line, (size_t)n, stdout);
            else cut_units(line, (size_t)n, o_chars != 0, stdout);
            if (keep) putchar(delim);
        }
        if (ferror(f)) {
            fprintf(stderr, "cut: %s: %s\n", name, strerror(errno));
            failed = 1;
        }
        if (f != stdin) fclose(f);
    }
    free(line);
    if (fflush(stdout) || ferror(stdout)) failed = 1;
    return failed;
}
