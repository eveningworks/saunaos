// seq -- a sequence of numbers.
//
// WHOLE NUMBERS ARE COUNTED EXACTLY, in 64-bit integers; a sequence with
// a fraction anywhere is floating point, value i computed as
// FIRST + i * INCREMENT rather than summed, so 0 .1 1 ends at 1 and not
// at 0.9999999. A negative number is an operand, not an option:
// `seq -5 -1 -10`.
#include "base/uargs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int o_equal;
static const char *o_sep, *o_fmt;

static const struct uargs_opt OPTS[] = {
    { "separator", 's', "STRING", "put STRING between the numbers (default: a newline)", 0, &o_sep, 0 },
    { "equal-width", 'w', 0, "pad with leading zeros to one width", &o_equal, 0, 0 },
    { "format", 'f', "FORMAT", "print each number with a printf floating-point FORMAT (%g, %.2f...)", 0, &o_fmt, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "seq",
    .usage = "[OPTION]... LAST\n[OPTION]... FIRST LAST\n[OPTION]... FIRST INCREMENT LAST",
    .summary = "Print the numbers from FIRST (default 1) to LAST, INCREMENT (default 1) apart.",
    .opts = OPTS,
    .notes = "  seq 5    seq 0 .25 1    seq -w 8 10    seq -s, 3    seq -f 'img%03g.png' 3",
};

static int is_number(const char *s) {
    char *e;
    if (!*s) return 0;
    errno = 0;
    double v = strtod(s, &e);
    return !*e && !errno && v == v && v - v == 0;   // no nan, no inf: GNU refuses them
}

static int is_integer(const char *s) {
    if (*s == '-' || *s == '+') s++;
    if (!*s) return 0;
    for (; *s; s++) if (*s < '0' || *s > '9') return 0;
    return 1;
}

// Digits after the point, for the precision a floating sequence prints at.
static int decimals(const char *s) {
    const char *d = strchr(s, '.');
    if (!d) return 0;
    int n = 0;
    while (d[1 + n] >= '0' && d[1 + n] <= '9') n++;
    return n;
}

// A -f FORMAT holds exactly one floating conversion, and %% otherwise.
static int format_ok(const char *f) {
    int convs = 0;
    for (; *f; f++) {
        if (*f != '%') continue;
        if (f[1] == '%') { f++; continue; }
        f++;
        while (*f && strchr("-+ #0'", *f)) f++;
        while (*f >= '0' && *f <= '9') f++;
        if (*f == '.') { f++; while (*f >= '0' && *f <= '9') f++; }
        if (!*f || !strchr("eEfFgGaA", *f)) return 0;
        convs++;
    }
    return convs == 1;
}

int main(int argc, char **argv) {
    // "--" before the first negative number, so the parser leaves it be.
    char **av = malloc((size_t)(argc + 2) * sizeof *av);
    if (!av) { perror("seq"); return 1; }
    int ac = 0;
    for (int i = 0, done = 0; i < argc; i++) {
        const char *s = argv[i];
        if (i && !done) {
            if (!strcmp(s, "--")) done = 1;
            else if (s[0] == '-' && (s[1] == '.' || (s[1] >= '0' && s[1] <= '9')) && is_number(s)) {
                av[ac++] = "--";
                done = 1;
            } else if (!strcmp(s, "-s") || !strcmp(s, "-f") || !strcmp(s, "--separator") ||
                       !strcmp(s, "--format")) {
                av[ac++] = argv[i++];
                if (i >= argc) break;
                s = argv[i];
            }
        }
        av[ac++] = (char *)s;
    }
    av[ac] = 0;

    struct uargs a;
    if (uargs_parse(&a, &PROG, ac, av)) return a.status;
    if (a.argc < 1) return uargs_error(&PROG, "missing operand");
    if (a.argc > 3) return uargs_error(&PROG, "extra operand '%s'", a.argv[3]);
    for (int i = 0; i < a.argc; i++)
        if (!is_number(a.argv[i])) return uargs_error(&PROG, "invalid number: '%s'", a.argv[i]);
    const char *first = a.argc > 1 ? a.argv[0] : "1";
    const char *incr = a.argc > 2 ? a.argv[1] : "1";
    const char *last = a.argv[a.argc - 1];
    if (o_fmt && !format_ok(o_fmt)) return uargs_error(&PROG, "invalid format: '%s'", o_fmt);
    if (o_fmt && o_equal) return uargs_error(&PROG, "-f and -w cannot be used together");
    if (strtod(incr, 0) == 0) return uargs_error(&PROG, "the increment cannot be zero");
    const char *sep = o_sep ? o_sep : "\n";

    if (!o_fmt && is_integer(first) && is_integer(incr) && is_integer(last)) {
        errno = 0;
        long long f = strtoll(first, 0, 10), d = strtoll(incr, 0, 10), l = strtoll(last, 0, 10);
        if (errno) return uargs_error(&PROG, "a number is out of range");
        int width = 0;
        if (o_equal) {
            char b1[32], b2[32];
            int w1 = snprintf(b1, sizeof b1, "%lld", f), w2 = snprintf(b2, sizeof b2, "%lld", l);
            width = w1 > w2 ? w1 : w2;
        }
        int any = 0;
        for (long long v = f; d > 0 ? v <= l : v >= l;) {
            if (any) fputs(sep, stdout);
            printf("%0*lld", width, v);
            any = 1;
            if (__builtin_add_overflow(v, d, &v)) break;
        }
        if (any) putchar('\n');
    } else {
        double f = strtod(first, 0), d = strtod(incr, 0), l = strtod(last, 0);
        int prec = decimals(first) > decimals(incr) ? decimals(first) : decimals(incr);
        int width = 0;
        if (o_equal) {
            char b[64];
            int w1 = snprintf(b, sizeof b, "%.*f", prec, f), w2 = snprintf(b, sizeof b, "%.*f", prec, l);
            width = w1 > w2 ? w1 : w2;
        }
        // A last value within rounding of LAST is still printed: 0 .1 1 reaches 1.
        double slack = (d > 0 ? d : -d) * 1e-9;
        int any = 0;
        for (long long i = 0;; i++) {
            double v = f + (double)i * d;
            if (d > 0 ? v > l + slack : v < l - slack) break;
            if (any) fputs(sep, stdout);
            if (o_fmt) printf(o_fmt, v);
            else printf("%0*.*f", width, prec, v);
            any = 1;
        }
        if (any) putchar('\n');
    }
    fflush(stdout);
    free(av);
    return ferror(stdout) ? 1 : 0;
}
