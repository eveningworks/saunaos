// hexdump -- a file's bytes in hexadecimal, with the text beside them:
// BSD's `hexdump -C`, the form everyone asks for, as the only one.
#include "base/uargs.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int o_canon, o_all;
static const char *o_len, *o_skip;

static const struct uargs_opt OPTS[] = {
    { "length", 'n', "N", "show at most N bytes", 0, &o_len, 0 },
    { "skip", 's', "N", "leave out the first N bytes", 0, &o_skip, 0 },
    { "no-squeezing", 'v', 0, "show repeated lines, not a * for them", &o_all, 0, 0 },
    { "canonical", 'C', 0, "the form it always has; taken for BSD's sake", &o_canon, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "hexdump",
    .usage = "[OPTION]... [FILE]...",
    .summary = "Show the bytes of the FILEs, one after the other, or of standard input: the offset,\n"
               "16 bytes in hexadecimal, and the same bytes as text.",
    .opts = OPTS,
    .notes = "N is decimal, 0x hexadecimal, or ends in k or M (1024s).\n"
             "  hexdump -n 64 /bin/ls    hexdump -s 0x200 -n 1k disk.img    echo hi | hexdump",
};

static int number(const char *s, unsigned long long *out) {
    char *e;
    if (*s < '0' || *s > '9') return 0;
    errno = 0;
    unsigned long long v = strtoull(s, &e, s[0] == '0' && (s[1] == 'x' || s[1] == 'X') ? 16 : 10);
    unsigned shift = *e == 'k' || *e == 'K' ? 10 : *e == 'M' ? 20 : 0;
    if (shift) e++;
    if (errno || *e || (shift && v >> (64 - shift))) return 0;
    *out = v << shift;
    return 1;
}

// The FILEs as one stream.
static char **g_files;
static int g_nfiles, g_next, g_bad;
static FILE *g_in;

static int next_file(void) {
    for (;;) {
        if (g_in && g_in != stdin) fclose(g_in);
        g_in = 0;
        if (g_next >= g_nfiles) return 0;
        const char *p = g_files[g_next++];
        g_in = strcmp(p, "-") ? fopen(p, "r") : stdin;
        if (g_in) return 1;
        fprintf(stderr, "hexdump: %s: %s\n", p, strerror(errno));
        g_bad = 1;
    }
}

static size_t take(unsigned char *b, size_t n) {
    size_t got = 0;
    while (got < n && g_in) {
        size_t r = fread(b + got, 1, n - got, g_in);
        got += r;
        if (r) continue;
        if (ferror(g_in)) {
            fprintf(stderr, "hexdump: %s: %s\n", g_files[g_next - 1], strerror(errno));
            g_bad = 1;
        }
        next_file();
    }
    return got;
}

static void line(unsigned long long at, const unsigned char *b, size_t n) {
    static const char HEX[] = "0123456789abcdef";
    char out[96];
    int k = snprintf(out, sizeof out, "%08llx  ", at);
    for (size_t i = 0; i < 16; i++) {
        out[k++] = i < n ? HEX[b[i] >> 4] : ' ';
        out[k++] = i < n ? HEX[b[i] & 15] : ' ';
        out[k++] = ' ';
        if (i == 7) out[k++] = ' ';
    }
    out[k++] = ' ';
    out[k++] = '|';
    for (size_t i = 0; i < n; i++) out[k++] = b[i] >= 32 && b[i] < 127 ? (char)b[i] : '.';
    out[k++] = '|';
    out[k++] = '\n';
    fwrite(out, 1, (size_t)k, stdout);
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    unsigned long long left = ~0ull, skip = 0, at = 0;
    if (o_len && !number(o_len, &left)) return uargs_error(&PROG, "invalid number: '%s'", o_len);
    if (o_skip && !number(o_skip, &skip)) return uargs_error(&PROG, "invalid number: '%s'", o_skip);
    static char *std[] = { "-" };
    g_files = a.argc ? a.argv : std;
    g_nfiles = a.argc ? a.argc : 1;
    if (!next_file()) return 1;

    unsigned char b[16], last[16];
    // A seek where the file has one; a pipe is read past.
    if (skip && g_nfiles == 1 && fseek(g_in, 0, SEEK_END) == 0) {
        long end = ftell(g_in);
        unsigned long long to = end > 0 && skip > (unsigned long long)end ? (unsigned long long)end : skip;
        fseek(g_in, (long)to, SEEK_SET);
        at = to;
    }
    while (at < skip) {
        size_t r = take(b, skip - at < 16 ? (size_t)(skip - at) : 16);
        if (!r) break;
        at += r;
    }
    int have_last = 0, starred = 0;
    while (left) {
        size_t n = take(b, left < 16 ? (size_t)left : 16);
        if (!n) break;
        if (!o_all && n == 16 && have_last && !memcmp(b, last, 16)) {
            if (!starred) puts("*");
            starred = 1;
        } else {
            line(at, b, n);
            starred = 0;
        }
        memcpy(last, b, n);
        have_last = n == 16;
        at += n;
        left -= n;
        if (ferror(stdout)) return 1;
    }
    if (at) printf("%08llx\n", at);
    return g_bad;
}
