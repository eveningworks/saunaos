// cmp -- are two files the same, and where do they part? Byte by byte, for
// any file; diff is the one for lines.
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "base/uargs.h"
#include "base/ucatfiles.h"

enum { SAME, DIFFERENT, TROUBLE };

static int o_silent, o_silent2, o_all, o_print;
static const char *o_skip, *o_count;

static const struct uargs_opt OPTS[] = {
    { "silent", 's', 0, "say nothing: the exit status is the answer", &o_silent, 0, 0 },
    { "quiet", 0, 0, "the same as --silent", &o_silent2, 0, 0 },
    { "verbose", 'l', 0, "every byte that differs: where, and both values in octal", &o_all, 0, 0 },
    { "print-bytes", 'b', 0, "show the bytes as characters too", &o_print, 0, 0 },
    { "ignore-initial", 'i', "N[:M]", "pass over the first N bytes of both, or N of the first and M of the second", 0, &o_skip, 0 },
    { "bytes", 'n', "N", "compare at most N bytes", 0, &o_count, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "cmp",
    .usage = "[OPTION]... FILE1 [FILE2 [SKIP1 [SKIP2]]]",
    .summary = "Compare two files byte by byte, and say where they first differ. Standard input is\n"
               "FILE2 when it is left out, and -. SKIP1 and SKIP2 are the bytes to pass over in each.",
    .opts = OPTS,
    .notes = "N, M and the SKIPs are decimal, 0x hexadecimal, or end in b (512), k, M or G (1024s).\n"
             "Exit status: 0 when they are the same, 1 when they differ, 2 on an error.\n"
             "  cmp a.img b.img    cmp -l a.bin b.bin    cmp -s old new && echo unchanged",
};

static int cannot(const char *name) {
    int why = errno;
    fflush(stdout);
    if (!o_silent) fprintf(stderr, "cmp: %s: %s\n", name, strerror(why));
    return TROUBLE;
}

// As cat -v writes it: ^A, M-a.
static const char *visible(int c, char out[8]) {
    char *p = out;
    if (c >= 128) { *p++ = 'M'; *p++ = '-'; c -= 128; }
    if (c < 32 || c == 127) { *p++ = '^'; c ^= 64; }
    *p++ = (char)c;
    *p = '\0';
    return out;
}

static struct { const char *name; FILE *f; uint64_t skip; unsigned char buf[32768]; size_t n; } g_side[2];

static int skip(FILE *f, uint64_t n) {
    static unsigned char over[4096];
    struct stat st;
    if (fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode)) return n <= INT64_MAX && fseek(f, (long)n, SEEK_CUR) == 0;
    while (n) {
        size_t got = fread(over, 1, n < sizeof over ? (size_t)n : sizeof over, f);
        if (!got) return !ferror(f);
        n -= got;
    }
    return 1;
}

// How wide the places are written with -l: as the last one could be.
static int place_width(uint64_t limit) {
    for (int i = 0; i < 2; i++) {
        struct stat st;
        if (fstat(fileno(g_side[i].f), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        uint64_t left = (uint64_t)st.st_size > g_side[i].skip ? (uint64_t)st.st_size - g_side[i].skip : 0;
        if (left < limit) limit = left;
    }
    return snprintf(0, 0, "%llu", (unsigned long long)limit);
}

static int compare(uint64_t limit) {
    uint64_t at = 0, line = 1;
    int width = place_width(limit), differ = 0, last = '\n';
    char x[8], y[8];
    while (at < limit) {
        size_t want = limit - at < sizeof g_side[0].buf ? (size_t)(limit - at) : sizeof g_side[0].buf;
        for (int i = 0; i < 2; i++) {
            g_side[i].n = fread(g_side[i].buf, 1, want, g_side[i].f);
            if (ferror(g_side[i].f)) return cannot(g_side[i].name);
        }
        const unsigned char *a = g_side[0].buf, *b = g_side[1].buf;
        size_t n = g_side[0].n < g_side[1].n ? g_side[0].n : g_side[1].n;
        for (size_t i = 0; i < n; i++) {
            if (a[i] == b[i]) { line += (last = a[i]) == '\n'; continue; }
            differ = 1;
            if (o_silent) return DIFFERENT;
            unsigned long long place = at + i + 1;
            if (!o_all) {
                printf("%s %s differ: byte %llu, line %llu", g_side[0].name, g_side[1].name, place, (unsigned long long)line);
                if (o_print) printf(" is %3o %s %3o %s", a[i], visible(a[i], x), b[i], visible(b[i], y));
                putchar('\n');
                return DIFFERENT;
            }
            if (o_print) printf("%*llu %3o %-4s %3o %s\n", width, place, a[i], visible(a[i], x), b[i], visible(b[i], y));
            else printf("%*llu %3o %3o\n", width, place, a[i], b[i]);
        }
        at += n;
        if (g_side[0].n != g_side[1].n) {
            if (o_silent) return DIFFERENT;
            const char *ended = g_side[g_side[1].n < g_side[0].n].name;
            fflush(stdout);
            if (!at) fprintf(stderr, "cmp: EOF on '%s' which is empty\n", ended);
            else if (o_all) fprintf(stderr, "cmp: EOF on '%s' after byte %llu\n", ended, (unsigned long long)at);
            else fprintf(stderr, "cmp: EOF on '%s' after byte %llu, %sline %llu\n", ended, (unsigned long long)at,
                         last == '\n' ? "" : "in ", (unsigned long long)(line - (last == '\n')));
            return DIFFERENT;
        }
        if (n < want) break;
    }
    return differ ? DIFFERENT : SAME;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (!a.argc) return uargs_error(&PROG, "no file given");
    if (a.argc > 4) return uargs_error(&PROG, "too many arguments: '%s'", a.argv[4]);
    o_silent |= o_silent2;
    if (o_silent && o_all) return uargs_error(&PROG, "-l and -s are opposites: give one");

    if (o_skip) {
        char first[32];
        const char *colon = strchr(o_skip, ':');
        snprintf(first, sizeof first, "%.*s", colon ? (int)(colon - o_skip) : (int)sizeof first, o_skip);
        if (!ucatfiles_count(first, &g_side[0].skip) || !ucatfiles_count(colon ? colon + 1 : first, &g_side[1].skip))
            return uargs_error(&PROG, "not a number of bytes: '%s'", o_skip);
    }
    for (int i = 2; i < a.argc; i++)
        if (!ucatfiles_count(a.argv[i], &g_side[i - 2].skip)) return uargs_error(&PROG, "not a number of bytes: '%s'", a.argv[i]);
    uint64_t limit = UINT64_MAX;
    if (o_count && !ucatfiles_count(o_count, &limit)) return uargs_error(&PROG, "not a number of bytes: '%s'", o_count);

    for (int i = 0; i < 2; i++) g_side[i].name = i < a.argc ? a.argv[i] : "-";
    int in[2] = { !strcmp(g_side[0].name, "-"), !strcmp(g_side[1].name, "-") };
    if (in[0] && in[1]) return SAME;       // standard input is the same as itself
    for (int i = 0; i < 2; i++) {
        g_side[i].f = in[i] ? stdin : fopen(g_side[i].name, "r");
        if (!g_side[i].f || !skip(g_side[i].f, g_side[i].skip)) return cannot(g_side[i].name);
    }
    int got = compare(limit);
    if (fflush(stdout) != 0 || ferror(stdout)) return cannot("standard output");
    return got;
}
