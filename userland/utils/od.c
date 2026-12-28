// od -- a file's bytes as numbers or characters, in the form POSIX gives:
// what a script reads a random number or a byte's value with
// (`od -An -N4 -tu4 /dev/urandom`). For a person, hexdump is the plainer one.
#include "base/uargs.h"
#include "base/ucatfiles.h"
#include "base/ugrow.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// One -t: how a unit of `size` bytes is written, `width` columns at most.
struct form { char kind; int size, width, text, place; };
static struct form *g_form;
static int g_nform, g_form_cap;
static int g_place;   // where the option stands among the others: the order the forms are written in

static int o_all, o_width;
static const char *o_address, *o_skip, *o_count, *o_bytes;

static int add_form(char kind, int size, int text) {
    static const int OCT[] = { 0, 3, 6, 0, 11, 0, 0, 0, 22 }, DEC[] = { 0, 4, 6, 0, 11, 0, 0, 0, 20 },
                     UNS[] = { 0, 3, 5, 0, 10, 0, 0, 0, 20 };
    int width = kind == 'o' ? OCT[size] : kind == 'd' ? DEC[size] : kind == 'u' ? UNS[size] :
                kind == 'x' ? 2 * size : kind == 'f' ? (size == 4 ? 15 : 24) : 3;
    if (g_nform == 255 || !UGROW(g_form, g_form_cap, g_nform + 1)) return 1;
    g_form[g_nform] = (struct form){ kind, size, width, text, g_place * 256 + g_nform };
    g_nform++;
    return 0;
}

// "x1", "dL", "fD", "cz", or several in a row.
static int add_types(const char *s) {
    if (!*s) return 1;
    while (*s) {
        char kind = *s++;
        int size = 1;
        if (kind == 'a' || kind == 'c') {
            // one byte each, always
        } else if (strchr("doux", kind)) {
            size = 4;
            if (*s >= '0' && *s <= '9') size = (int)strtol(s, (char **)&s, 10);
            else if (*s == 'C') { size = 1; s++; }
            else if (*s == 'S') { size = 2; s++; }
            else if (*s == 'I') { size = 4; s++; }
            else if (*s == 'L') { size = 8; s++; }
            if (size != 1 && size != 2 && size != 4 && size != 8) return 1;
        } else if (kind == 'f') {
            size = 8;
            if (*s >= '0' && *s <= '9') size = (int)strtol(s, (char **)&s, 10);
            else if (*s == 'F') { size = 4; s++; }
            else if (*s == 'D') { size = 8; s++; }
            if (size != 4 && size != 8) return 1;
        } else {
            return 1;
        }
        int text = *s == 'z';
        s += text;
        if (add_form(kind, size, text)) return 1;
    }
    return 0;
}

static int o_short[10];
static const char *const SHORT[] = { "a", "o1", "c", "u2", "f4", "d4", "d8", "o2", "d2", "x2" };

static const struct uargs_opt OPTS[] = {
    { "address-radix", 'A', "RADIX", "offsets in RADIX: o octal, d decimal, x hexadecimal, n none", 0, &o_address, 0 },
    { "format", 't', "TYPE", "write each unit as TYPE; may be repeated, each on a line of its own", &g_place, 0, add_types },
    { "skip-bytes", 'j', "N", "leave out the first N bytes", 0, &o_skip, 0 },
    { "read-bytes", 'N', "N", "show at most N bytes", 0, &o_count, 0 },
    { "output-duplicates", 'v', 0, "show repeated lines, not a * for them", &o_all, 0, 0 },
    { "width", 'w', "[N]", "N bytes a line (16; 32 when N is left out)", &o_width, &o_bytes, 0 },
    { 0, 'a', 0, "the same as -t a", &o_short[0], 0, 0 },
    { 0, 'b', 0, "the same as -t o1", &o_short[1], 0, 0 },
    { 0, 'c', 0, "the same as -t c", &o_short[2], 0, 0 },
    { 0, 'd', 0, "the same as -t u2", &o_short[3], 0, 0 },
    { 0, 'f', 0, "the same as -t f4", &o_short[4], 0, 0 },
    { 0, 'i', 0, "the same as -t d4", &o_short[5], 0, 0 },
    { 0, 'l', 0, "the same as -t d8", &o_short[6], 0, 0 },
    { 0, 'o', 0, "the same as -t o2", &o_short[7], 0, 0 },
    { 0, 's', 0, "the same as -t d2", &o_short[8], 0, 0 },
    { 0, 'x', 0, "the same as -t x2", &o_short[9], 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "od",
    .usage = "[OPTION]... [FILE]...",
    .summary = "Show the bytes of the FILEs, one after the other, or of standard input, as numbers\n"
               "or characters: octal in twos unless a TYPE is given.",
    .opts = OPTS,
    .notes = "TYPE is a (a character's name) or c (the character, or a backslash escape); or d, o,\n"
             "u, x or f (signed, octal, unsigned, hexadecimal, floating point) and the unit's\n"
             "bytes: 1, 2, 4 or 8, or C, S, I, L; F, D for f. A z after it adds the line's text.\n"
             "N is decimal, 0x hexadecimal, or ends in b (512), k, M or G (1024s).\n"
             "  od -c notes.txt    od -An -tx1 key.bin    od -An -N4 -tu4 /dev/urandom",
};

// The fewest digits that read back as the same number.
static void floating(char *out, size_t cap, double v, int is_float) {
    for (int digits = 1; digits <= 17; digits++) {
        snprintf(out, cap, "%.*g", digits, v);
        if (v != v || (is_float ? strtof(out, 0) == (float)v : strtod(out, 0) == v)) return;
    }
}

static void unit(char *out, size_t cap, const struct form *f, const unsigned char *b) {
    static const char *const NAMES[] = {
        "nul", "soh", "stx", "etx", "eot", "enq", "ack", "bel", "bs", "ht", "nl", "vt", "ff", "cr", "so", "si",
        "dle", "dc1", "dc2", "dc3", "dc4", "nak", "syn", "etb", "can", "em", "sub", "esc", "fs", "gs", "rs", "us",
        "sp",
    };
    uint64_t u = 0;
    memcpy(&u, b, (size_t)f->size);
    int64_t d = (int64_t)(u << (64 - 8 * f->size)) >> (64 - 8 * f->size);
    switch (f->kind) {
    case 'a':
        u &= 0x7F;
        if (u <= 32) snprintf(out, cap, "%s", NAMES[u]);
        else if (u == 127) snprintf(out, cap, "del");
        else snprintf(out, cap, "%c", (int)u);
        break;
    case 'c': {
        static const char FROM[] = "\a\b\t\n\v\f\r", TO[] = "abtnvfr";
        const char *e = u ? strchr(FROM, (int)u) : 0;
        if (!u) snprintf(out, cap, "\\0");
        else if (e) snprintf(out, cap, "\\%c", TO[e - FROM]);
        else if (u >= 32 && u < 127) snprintf(out, cap, "%c", (int)u);
        else snprintf(out, cap, "%03o", (unsigned)u);
        break;
    }
    case 'd': snprintf(out, cap, "%lld", (long long)d); break;
    case 'u': snprintf(out, cap, "%llu", (unsigned long long)u); break;
    case 'o': snprintf(out, cap, "%0*llo", f->width, (unsigned long long)u); break;
    case 'x': snprintf(out, cap, "%0*llx", f->width, (unsigned long long)u); break;
    case 'f': {
        float s;
        double v;
        memcpy(&s, b, sizeof s);
        memcpy(&v, b, sizeof v);
        floating(out, cap, f->size == 4 ? (double)s : v, f->size == 4);
        break;
    }
    }
}

// `n` of the line's `full` bytes in one form; `columns` is the widest form's,
// and a narrower one is spread over them, so the units stand under each other.
static void line(const struct form *f, const unsigned char *b, int n, int full, int columns) {
    int units = full / f->size, spare = columns - units * f->width, used = 0;
    for (int k = 0; k < units && k * f->size < n; k++) {
        char s[40];
        unit(s, sizeof s, f, b + k * f->size);
        int gap = spare * (units - k) / units - spare * (units - k - 1) / units;
        used += printf("%*s", gap + f->width, s);
    }
    if (f->text) {
        printf("%*s  >", columns - used, "");
        for (int i = 0; i < n; i++) putchar(b[i] >= 32 && b[i] < 127 ? b[i] : '.');
        putchar('<');
    }
    putchar('\n');
}

static int address(uint64_t at) {
    switch (o_address ? *o_address : 'o') {
    case 'd': return printf("%07llu", (unsigned long long)at);
    case 'x': return printf("%06llx", (unsigned long long)at);
    case 'n': return 0;
    default:  return printf("%07llo", (unsigned long long)at);
    }
}

static int by_place(const void *a, const void *b) {
    const struct form *x = a, *y = b;
    return x->place - y->place;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    for (int i = 0; i < 10; i++) {
        g_place = o_short[i];
        if (g_place && add_types(SHORT[i])) return uargs_error(&PROG, "out of memory");
    }
    if (!g_nform && add_types("o2")) return uargs_error(&PROG, "out of memory");
    qsort(g_form, (size_t)g_nform, sizeof *g_form, by_place);
    if (o_address && (!*o_address || !strchr("doxn", *o_address) || o_address[1]))
        return uargs_error(&PROG, "invalid radix: '%s' (o, d, x or n)", o_address);

    uint64_t left = UINT64_MAX, skip = 0, width = o_width ? 32 : 16;
    if (o_count && !ucatfiles_count(o_count, &left)) return uargs_error(&PROG, "invalid number: '%s'", o_count);
    if (o_skip && !ucatfiles_count(o_skip, &skip)) return uargs_error(&PROG, "invalid number: '%s'", o_skip);
    if (o_bytes && (!ucatfiles_count(o_bytes, &width) || !width || width > 65536))
        return uargs_error(&PROG, "invalid width: '%s'", o_bytes);
    int full = (int)width, columns = 0;
    for (int i = 0; i < g_nform; i++) {
        const struct form *f = &g_form[i];
        if (full % f->size) return uargs_error(&PROG, "%d bytes a line do not divide into units of %d", full, f->size);
        int c = full / f->size * (f->width + 1);
        if (c > columns) columns = c;
    }
    unsigned char *b = calloc(2, width);
    if (!b) return uargs_error(&PROG, "out of memory");
    unsigned char *last = b + full;

    struct ucatfiles in;
    if (!ucatfiles_begin(&in, PROG.name, a.argv, a.argc, o_count != 0)) return 1;
    uint64_t at = ucatfiles_skip(&in, skip);
    if (at < skip) {
        fprintf(stderr, "od: there are only %llu bytes to skip\n", (unsigned long long)at);
        return 1;
    }
    int have_last = 0, starred = 0;
    while (left) {
        size_t n = ucatfiles_read(&in, b, left < width ? (size_t)left : (size_t)width);
        if (!n) break;
        // A unit the end cuts short is filled up with zeros.
        if (n < width) memset(b + n, 0, width - n);
        if (!o_all && n == width && have_last && !memcmp(b, last, width)) {
            if (!starred) puts("*");
            starred = 1;
        } else {
            int indent = address(at);
            for (int i = 0; i < g_nform; i++) {
                if (i) printf("%*s", indent, "");
                line(&g_form[i], b, (int)n, full, columns);
            }
            starred = 0;
        }
        memcpy(last, b, width);
        have_last = n == width;
        at += n;
        left -= n;
        if (ferror(stdout)) return 1;
    }
    if (address(at)) putchar('\n');
    return fflush(stdout) || in.failed;
}
