// uniq -- adjacent repeated lines, collapsed, counted or picked out.
//
// ADJACENT only, as everywhere: `sort | uniq` is the idiom, and uniq on
// its own input holds one line, not a set. -f, -s and -w narrow what is
// compared; the line printed is always the first of its run, whole.
#include "base/uargs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int o_count, o_repeated, o_unique, o_icase, o_zero;
static const char *o_fields, *o_chars, *o_width;

static const struct uargs_opt OPTS[] = {
    { "count", 'c', 0, "put how many times each line occurred before it", &o_count, 0, 0 },
    { "repeated", 'd', 0, "print only lines that occur more than once", &o_repeated, 0, 0 },
    { "unique", 'u', 0, "print only lines that occur once", &o_unique, 0, 0 },
    { "ignore-case", 'i', 0, "compare without case (ASCII)", &o_icase, 0, 0 },
    { "skip-fields", 'f', "N", "compare after the first N blank-separated fields", 0, &o_fields, 0 },
    { "skip-chars", 's', "N", "compare after the first N characters (after -f)", 0, &o_chars, 0 },
    { "check-chars", 'w', "N", "compare at most N characters", 0, &o_width, 0 },
    { "zero-terminated", 'z', 0, "lines end with NUL, not newline", &o_zero, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "uniq",
    .usage = "[OPTION]... [INPUT [OUTPUT]]",
    .summary = "Write INPUT (or standard input) to OUTPUT (or standard output) with each\n"
               "run of equal adjacent lines written once.",
    .opts = OPTS,
    .notes = "Only ADJACENT lines are compared: sort the input first to collapse every repeat.\n"
             "Characters are UTF-8 characters, not bytes.",
};

static int is_blank(char c) { return c == ' ' || c == '\t'; }

static size_t utf8_step(const char *s, size_t n) {
    size_t i = 1;
    while (i < n && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
    return i;
}

static long n_fields = 0, n_chars = 0, n_width = -1;

// The part of a line that is compared.
static void compared(const char *s, size_t n, const char **b, size_t *len) {
    size_t i = 0;
    for (long f = 0; f < n_fields; f++) {
        while (i < n && is_blank(s[i])) i++;
        while (i < n && !is_blank(s[i])) i++;
    }
    for (long c = 0; c < n_chars && i < n; c++) i += utf8_step(s + i, n - i);
    size_t e = n;
    if (n_width >= 0) {
        e = i;
        for (long c = 0; c < n_width && e < n; c++) e += utf8_step(s + e, n - e);
    }
    *b = s + i;
    *len = e - i;
}

static int same(const char *a, size_t an, const char *b, size_t bn) {
    const char *ab, *bb;
    size_t al, bl;
    compared(a, an, &ab, &al);
    compared(b, bn, &bb, &bl);
    if (al != bl) return 0;
    if (!o_icase) return !memcmp(ab, bb, al);
    for (size_t i = 0; i < al; i++) {
        unsigned char x = (unsigned char)ab[i], y = (unsigned char)bb[i];
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return 1;
}

static int parse_count(const char *s, long *out) {
    char *e;
    if (!s) return 1;
    errno = 0;
    long v = strtol(s, &e, 10);
    if (!*s || *e || v < 0 || errno) return 0;
    *out = v;
    return 1;
}

static void emit(FILE *out, const char *s, size_t n, long count, char delim) {
    if ((o_repeated && count < 2) || (o_unique && count > 1)) return;
    if (o_count) fprintf(out, "%7ld ", count);
    fwrite(s, 1, n, out);
    putc(delim, out);
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (!parse_count(o_fields, &n_fields)) return uargs_error(&PROG, "invalid number of fields: '%s'", o_fields);
    if (!parse_count(o_chars, &n_chars)) return uargs_error(&PROG, "invalid number of characters: '%s'", o_chars);
    if (!parse_count(o_width, &n_width)) return uargs_error(&PROG, "invalid number of characters: '%s'", o_width);
    if (a.argc > 2) return uargs_error(&PROG, "extra operand '%s'", a.argv[2]);
    char delim = o_zero ? '\0' : '\n';

    FILE *in = stdin, *out = stdout;
    if (a.argc >= 1 && strcmp(a.argv[0], "-") && !(in = fopen(a.argv[0], "r"))) {
        fprintf(stderr, "uniq: %s: %s\n", a.argv[0], strerror(errno));
        return 1;
    }
    if (a.argc == 2 && strcmp(a.argv[1], "-") && !(out = fopen(a.argv[1], "w"))) {
        fprintf(stderr, "uniq: %s: %s\n", a.argv[1], strerror(errno));
        return 1;
    }

    char *prev = 0, *cur = 0;
    size_t prev_cap = 0, cur_cap = 0;
    ssize_t prev_n = -1, n;
    long count = 0;
    while ((n = getdelim(&cur, &cur_cap, delim, in)) >= 0) {
        if (n > 0 && cur[n - 1] == delim) n--;
        if (prev_n >= 0 && same(prev, (size_t)prev_n, cur, (size_t)n)) {
            count++;
            continue;
        }
        if (prev_n >= 0) emit(out, prev, (size_t)prev_n, count, delim);
        char *t = prev; prev = cur; cur = t;
        size_t tc = prev_cap; prev_cap = cur_cap; cur_cap = tc;
        prev_n = n;
        count = 1;
    }
    if (prev_n >= 0) emit(out, prev, (size_t)prev_n, count, delim);
    int failed = ferror(in) != 0;
    if (failed) fprintf(stderr, "uniq: %s: %s\n", a.argc ? a.argv[0] : "-", strerror(errno));
    if (fflush(out) || ferror(out)) {
        fprintf(stderr, "uniq: %s: %s\n", a.argc == 2 ? a.argv[1] : "standard output", strerror(errno));
        failed = 1;
    }
    free(prev);
    free(cur);
    return failed;
}
