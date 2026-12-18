// tr -- translate, delete or squeeze characters of standard input.
//
// CHARACTERS ARE UTF-8 CODE POINTS, not bytes (GNU tr's are bytes):
// `tr äö ao` maps two letters rather than four bytes, and [:lower:] /
// [:upper:] are uutf8.h's case pairs (Latin, Greek, Cyrillic), so
// `tr '[:lower:]' '[:upper:]'` capitalises "äiti" and "šakki". A byte that is not valid
// UTF-8 passes through unchanged; \NNN above \177 names such a byte.
#include "base/uargs.h"
#include "base/uutf8.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RAW(b) (0x110000u + (uint32_t)(b))   // an undecodable byte, kept as itself
#define FAST 0x500u   // by table: every script uutf8.h knows the case of

static int o_complement, o_complement2, o_delete, o_squeeze, o_truncate;

static const struct uargs_opt OPTS[] = {
    { "complement", 'c', 0, "use every character NOT in SET1", &o_complement, 0, 0 },
    { 0, 'C', 0, "the same as -c", &o_complement2, 0, 0 },
    { "delete", 'd', 0, "delete the characters in SET1", &o_delete, 0, 0 },
    { "squeeze-repeats", 's', 0, "replace a run of one character of the last SET with one", &o_squeeze, 0, 0 },
    { "truncate-set1", 't', 0, "first cut SET1 to SET2's length", &o_truncate, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "tr",
    .usage = "[OPTION]... SET1 [SET2]",
    .summary = "Copy standard input to standard output, translating SET1's characters to\n"
               "SET2's, or deleting (-d) or squeezing (-s) them.",
    .opts = OPTS,
    .notes = "A SET is characters, a-z ranges, escapes (\\n \\t \\\\ \\NNN octal) and classes\n"
             "[:alpha:] [:digit:] [:alnum:] [:lower:] [:upper:] [:space:] [:blank:]\n"
             "[:punct:] [:print:] [:graph:] [:cntrl:] [:xdigit:]. In SET2, [c*N] is c N times\n"
             "and [c*] repeats c to SET1's length. A short SET2 is padded with its last character.\n"
             "  tr a-z A-Z    tr -d '\\r'    tr -s ' '    tr -c '[:alnum:]' '\\n'",
};

struct set { uint32_t *v; size_t n, cap; };

static int push(struct set *s, uint32_t c) {
    if (s->n == s->cap) {
        size_t cap = s->cap ? s->cap * 2 : 64;
        uint32_t *n = realloc(s->v, cap * sizeof *n);
        if (!n) return -1;
        s->v = n;
        s->cap = cap;
    }
    s->v[s->n++] = c;
    return 0;
}

// The case pairs [:lower:] and [:upper:] expand to, position by
// position: every letter whose case round-trips through uutf8.h's tables.
static void case_pairs(struct set *lo, struct set *up) {
    for (uint32_t c = 0; c < FAST; c++) {
        uint32_t u = uutf8_toupper(c);
        if (u != c && uutf8_tolower(u) == c) { push(lo, c); push(up, u); }
    }
}

static int ascii_class(const char *name, int c) {
    if (!strcmp(name, "alpha")) return (c | 32) >= 'a' && (c | 32) <= 'z';
    if (!strcmp(name, "digit")) return c >= '0' && c <= '9';
    if (!strcmp(name, "alnum")) return ascii_class("alpha", c) || ascii_class("digit", c);
    if (!strcmp(name, "space")) return c == ' ' || (c >= '\t' && c <= '\r');
    if (!strcmp(name, "blank")) return c == ' ' || c == '\t';
    if (!strcmp(name, "cntrl")) return c < 32 || c == 127;
    if (!strcmp(name, "print")) return c >= 32 && c < 127;
    if (!strcmp(name, "graph")) return c > 32 && c < 127;
    if (!strcmp(name, "punct")) return c > 32 && c < 127 && !ascii_class("alnum", c);
    if (!strcmp(name, "xdigit")) return ascii_class("digit", c) || ((c | 32) >= 'a' && (c | 32) <= 'f');
    return -1;
}

static int add_class(struct set *s, const char *name, int in_set2) {
    if (!strcmp(name, "lower") || !strcmp(name, "upper")) {
        struct set lo = { 0 }, up = { 0 };
        case_pairs(&lo, &up);
        struct set *src = name[0] == 'l' ? &lo : &up;
        for (size_t i = 0; i < src->n; i++) push(s, src->v[i]);
        free(lo.v);
        free(up.v);
        return 0;
    }
    if (in_set2 || ascii_class(name, 'a') < 0) return -1;
    for (int c = 0; c < 128; c++)
        if (ascii_class(name, c)) push(s, (uint32_t)c);
    if (!strcmp(name, "alpha") || !strcmp(name, "alnum")) add_class(s, "lower", 0), add_class(s, "upper", 0);
    return 0;
}

// One character of a SET: an escape, or a UTF-8 character.
static uint32_t one(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    if (s[0] == '\\' && s[1]) {
        static const char from[] = "abfnrtv", to[] = "\a\b\f\n\r\t\v";
        const char *e = strchr(from, s[1]);
        if (e && s[1]) { *p += 2; return (unsigned char)to[e - from]; }
        if (s[1] >= '0' && s[1] <= '7') {
            uint32_t v = 0;
            int i = 1;
            for (; i <= 3 && s[i] >= '0' && s[i] <= '7' && v * 8 + (s[i] - '0') < 256; i++) v = v * 8 + (s[i] - '0');
            *p += i;
            return v < 128 ? v : RAW(v);
        }
        *p += 2;
        return s[1];
    }
    int len = 1;
    uint32_t c = uutf8_decode(*p, -1, &len);
    if (len == 1 && s[0] >= 0x80) c = RAW(s[0]);   // not UTF-8: the byte itself
    *p += len;
    return c;
}

// Expands a SET. In SET2, `fill` is SET1's length for [c*]; returns -1 on
// a malformed set, with *why naming it.
static int parse_set(const char *p, struct set *s, int in_set2, size_t fill, const char **why) {
    size_t star_at = (size_t)-1;
    uint32_t star_c = 0;
    while (*p) {
        if (p[0] == '[' && p[1] == ':') {
            const char *e = strstr(p + 2, ":]");
            if (e) {
                char name[16];
                size_t n = (size_t)(e - p - 2);
                if (n >= sizeof name) { *why = "unknown class"; return -1; }
                memcpy(name, p + 2, n);
                name[n] = 0;
                if (add_class(s, name, in_set2) < 0) {
                    *why = in_set2 ? "only [:lower:] and [:upper:] may be in SET2" : "unknown class";
                    return -1;
                }
                p = e + 2;
                continue;
            }
        }
        if (p[0] == '[' && p[1] == '=') {
            const char *q = p + 2;
            uint32_t c = one(&q);
            if (q[0] == '=' && q[1] == ']') { push(s, c); p = q + 2; continue; }
        }
        if (in_set2 && p[0] == '[' && p[1]) {
            const char *q = p + 1;
            uint32_t c = one(&q);
            if (*q == '*') {
                q++;
                char *end;
                unsigned long n = strtoul(q, &end, *q == '0' ? 8 : 10);
                if (*end == ']') {
                    if (end == q) { star_at = s->n; star_c = c; }
                    else for (unsigned long i = 0; i < n; i++) push(s, c);
                    p = end + 1;
                    continue;
                }
            }
        }
        uint32_t c = one(&p);
        if (*p == '-' && p[1]) {
            p++;
            uint32_t hi = one(&p);
            if (hi < c) { *why = "a range runs backwards"; return -1; }
            for (uint32_t x = c; x <= hi; x++) if (push(s, x)) return -1;
            continue;
        }
        if (push(s, c)) return -1;
    }
    if (star_at != (size_t)-1) {
        size_t want = fill > s->n ? fill - s->n : 0;
        for (size_t i = 0; i < want; i++) push(s, 0);
        memmove(s->v + star_at + want, s->v + star_at, (s->n - want - star_at) * sizeof *s->v);
        for (size_t i = 0; i < want; i++) s->v[star_at + i] = star_c;
        if (!want && fill == 0) push(s, star_c);
    }
    return 0;
}

static int in_set(const struct set *s, const unsigned char *fast, uint32_t c) {
    if (c < FAST) return fast[c];
    for (size_t i = 0; i < s->n; i++) if (s->v[i] == c) return 1;
    return 0;
}

static void put_cp(uint32_t c) {
    if (c >= RAW(0)) { putchar((int)(c - RAW(0))); return; }
    char b[4];
    int n = uutf8_encode(c, b);
    fwrite(b, 1, (size_t)n, stdout);
}

// The next character of stdin, or -1 at the end. A byte that starts no
// valid sequence is one RAW character (the decoder's transition rule
// would make it the Latin-1 letter, and so change the bytes).
static unsigned char g_in[65536];
static size_t g_pos, g_len;
static int g_eof;

static int seq_len(unsigned char b) {
    return b >= 0xF0 && b <= 0xF4 ? 4 : b >= 0xE0 && b <= 0xEF ? 3 : b >= 0xC2 && b <= 0xDF ? 2 : 1;
}

static int64_t next_cp(void) {
    // Read only when nothing is buffered, or a character is cut at the
    // buffer's end -- and once each time, so a short line typed at a
    // terminal goes on at once.
    while (!g_eof && (g_pos == g_len || g_len - g_pos < (size_t)seq_len(g_in[g_pos]))) {
        memmove(g_in, g_in + g_pos, g_len - g_pos);
        g_len -= g_pos;
        g_pos = 0;
        // read(), not fread(): a pipe's or terminal's bytes now, not
        // when 64 KiB have gathered -- and what they made goes out first.
        fflush(stdout);
        ssize_t r = read(0, g_in + g_len, sizeof g_in - g_len);
        if (r <= 0) g_eof = r < 0 ? -1 : 1;
        else g_len += (size_t)r;
    }
    if (g_pos >= g_len) return -1;
    int len = 1;
    uint32_t c = uutf8_decode((const char *)g_in + g_pos, (int)(g_len - g_pos), &len);
    if (len == 1 && g_in[g_pos] >= 0x80) c = RAW(g_in[g_pos]);
    g_pos += (size_t)len;
    return c;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    int comp = o_complement || o_complement2;
    int translating = !o_delete && a.argc == 2;
    if (a.argc < 1) return uargs_error(&PROG, "missing operand");
    if (a.argc > 2) return uargs_error(&PROG, "extra operand '%s'", a.argv[2]);
    if (o_delete && !o_squeeze && a.argc == 2) return uargs_error(&PROG, "with -d and no -s, give one SET");
    if (o_delete && o_squeeze && a.argc != 2) return uargs_error(&PROG, "with -d and -s, give two SETs");
    if (!o_delete && !o_squeeze && a.argc != 2) return uargs_error(&PROG, "missing SET2 after '%s'", a.argv[0]);

    struct set s1 = { 0 }, s2 = { 0 };
    const char *why = "out of memory";
    if (parse_set(a.argv[0], &s1, 0, 0, &why)) return uargs_error(&PROG, "SET1: %s", why);
    if (a.argc == 2 && parse_set(a.argv[1], &s2, 1, comp ? 0 : s1.n, &why))
        return uargs_error(&PROG, "SET2: %s", why);
    if (translating && !s2.n) return uargs_error(&PROG, "SET2 is empty");
    if (translating && o_truncate && s1.n > s2.n) s1.n = s2.n;

    static unsigned char in1[FAST], in2[FAST];
    for (size_t i = 0; i < s1.n; i++) if (s1.v[i] < FAST) in1[s1.v[i]] = 1;
    for (size_t i = 0; i < s2.n; i++) if (s2.v[i] < FAST) in2[s2.v[i]] = 1;

    // The translation, last mapping of a character winning as in GNU tr.
    static uint32_t map[FAST];
    for (uint32_t c = 0; c < FAST; c++) map[c] = c;
    uint32_t pad = s2.n ? s2.v[s2.n - 1] : 0;
    if (translating && !comp)
        for (size_t i = 0; i < s1.n; i++)
            if (s1.v[i] < FAST) map[s1.v[i]] = i < s2.n ? s2.v[i] : pad;

    // What -s squeezes: SET2 when there is one, else SET1 (complemented by -c).
    const struct set *sq = a.argc == 2 ? &s2 : &s1;
    const unsigned char *sqf = a.argc == 2 ? in2 : in1;
    int sq_comp = a.argc == 1 && comp;

    int64_t last = -1;
    for (int64_t r; (r = next_cp()) >= 0;) {
        uint32_t c = (uint32_t)r;
        int member = in_set(&s1, in1, c) != comp;
        if (o_delete && member) continue;
        if (translating && member) {
            if (comp) c = pad;
            else if (c < FAST) c = map[c];
            else {
                for (size_t i = s1.n; i-- > 0;)
                    if (s1.v[i] == c) { c = i < s2.n ? s2.v[i] : pad; break; }
            }
        }
        if (o_squeeze && last == (int64_t)c && in_set(sq, sqf, c) != sq_comp) continue;
        put_cp(c);
        last = c;
    }
    fflush(stdout);
    if (g_eof < 0) { perror("tr: standard input"); return 1; }
    return ferror(stdout) ? 1 : 0;
}
