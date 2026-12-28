// hexdump -- a file's bytes in hexadecimal, with the text beside them:
// BSD's `hexdump -C`, the form everyone asks for, as the only one.
#include "base/uargs.h"
#include "base/ucatfiles.h"
#include <stdio.h>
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
    .notes = "N is decimal, 0x hexadecimal, or ends in b (512), k, M or G (1024s).\n"
             "  hexdump -n 64 /bin/ls    hexdump -s 0x200 -n 1k disk.img    echo hi | hexdump",
};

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
    uint64_t left = UINT64_MAX, skip = 0;
    if (o_len && !ucatfiles_count(o_len, &left)) return uargs_error(&PROG, "invalid number: '%s'", o_len);
    if (o_skip && !ucatfiles_count(o_skip, &skip)) return uargs_error(&PROG, "invalid number: '%s'", o_skip);
    struct ucatfiles in;
    if (!ucatfiles_begin(&in, PROG.name, a.argv, a.argc, o_len != 0)) return 1;

    unsigned char b[16], last[16];
    uint64_t at = ucatfiles_skip(&in, skip);
    int have_last = 0, starred = 0;
    while (left) {
        size_t n = ucatfiles_read(&in, b, left < 16 ? (size_t)left : 16);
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
    if (at) printf("%08llx\n", (unsigned long long)at);
    return in.failed;
}
