// expr -- work out an expression given as arguments: arithmetic, comparison,
// and text matched against a pattern. The shell's $(( )) and ${ } do most of
// it now; scripts written before them, and `expr "$x" : '\(...\)'`, need this.
//
// Every operator is an argument of its own, so nothing here is split into
// tokens: `expr 1+2` is one word, and prints it.
#include <errno.h>
#include <regex.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/uappend.h"
#include "base/uargs.h"
#include "base/uutf8.h"

static const struct uargs_prog PROG = {
    .name = "expr",
    .usage = "EXPRESSION",
    .summary = "Work out EXPRESSION, each number, text and operator an argument of its own, and\n"
               "print the result.",
    .notes = "From the loosest to the tightest:\n"
             "  A | B                A, unless it is empty or 0; then B\n"
             "  A & B                A, unless either is empty or 0; then 0\n"
             "  A < B, <= = != >= >  1 or 0: as numbers if both are, else as text\n"
             "  A + B, A - B, A * B, A / B, A % B\n"
             "  TEXT : PATTERN       what \\( \\) matched, or how many characters did\n"
             "  match TEXT PATTERN, substr TEXT FROM LENGTH, index TEXT CHARS, length TEXT\n"
             "  + WORD               WORD as text, even one like match or /\n"
             "  ( EXPRESSION )\n"
             "PATTERN is a basic regular expression, matched from TEXT's start. The shell reads\n"
             "* ( ) < > & and | first, so quote them.\n"
             "Exit status: 0, 1 if the result is empty or 0, 2 for a wrong EXPRESSION.\n"
             "  n=$(expr $n + 1)    expr \"$path\" : '.*/\\(.*\\)'    expr length \"$name\"",
};

enum { EX_NULL = 1, EX_SYNTAX = 2, EX_FAILED = 3, DEPTH_MAX = 200 };

static char **g_args;    // what is left, up to a NULL
static int g_depth;

static __attribute__((noreturn, format(printf, 2, 3))) void die(int status, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("expr: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(status);
}

// A value is text, always: "a number" is text that reads as one.
static char *copy(const char *s, size_t n) {
    char *d = malloc(n + 1);
    if (!d) die(EX_FAILED, "out of memory");
    memcpy(d, s, n);
    d[n] = '\0';
    return d;
}
static char *number(int64_t v) {
    char b[24];
    return copy(b, (size_t)snprintf(b, sizeof b, "%lld", (long long)v));
}

static int looks_like_number(const char *s) {
    if (*s == '-') s++;
    if (!*s) return 0;
    while (*s >= '0' && *s <= '9') s++;
    return !*s;
}
static int64_t value(const char *s) {
    if (!looks_like_number(s)) die(EX_SYNTAX, "'%s' is not a number", s);
    errno = 0;
    int64_t v = strtoll(s, 0, 10);
    if (errno) die(EX_FAILED, "%s is too large", s);
    return v;
}

// Empty, or a zero however long.
static int is_null(const char *s) {
    if (*s == '-' && s[1]) s++;
    while (*s == '0') s++;
    return !*s;
}

static int next_is(const char *word) {
    if (!*g_args || strcmp(*g_args, word)) return 0;
    g_args++;
    return 1;
}

static const char *last(void) { return g_args[-1]; }

// Text from its `from`th character on, `n` of them, both from 1.
static char *substring(const char *s, int64_t from, int64_t n) {
    if (from < 1 || n < 1) return copy("", 0);
    int len, size = (int)strlen(s), i = 0;
    for (; from > 1 && i < size; from--, i += len) uutf8_decode(s + i, size - i, &len);
    int start = i;
    for (; n > 0 && i < size; n--, i += len) uutf8_decode(s + i, size - i, &len);
    return copy(s + start, (size_t)(i - start));
}

// Where the first of `any`'s characters is in `s`, from 1; 0 for none.
static int64_t find_any(const char *s, const char *any) {
    int len, n;
    for (int at = 1; *s; s += len, at++) {
        uint32_t c = uutf8_decode(s, -1, &len);
        for (const char *p = any; *p; p += n) if (uutf8_decode(p, -1, &n) == c) return at;
    }
    return 0;
}

static char *match(const char *text, const char *pattern) {
    // In a group of its own, so that all of `a\|b` is held to the start.
    struct k_text t;
    uappend_grow(&t);
    k_append(&t, "^\\(%s\\)", pattern);
    char *whole = uappend_take(&t);
    if (!whole) die(EX_FAILED, "out of memory");
    regex_t re;
    int rc = regcomp(&re, whole, 0);
    if (rc) {
        char why[96];
        regerror(rc, &re, why, sizeof why);
        die(EX_SYNTAX, "%s: %s", pattern, why);
    }
    regmatch_t m[3];
    rc = regexec(&re, text, 3, m, 0);
    if (rc && rc != REG_NOMATCH) die(EX_FAILED, "out of memory");
    char *out;
    if (re.re_nsub > 1) {
        if (rc || m[2].rm_so < 0) out = copy("", 0);
        else out = copy(text + m[2].rm_so, (size_t)(m[2].rm_eo - m[2].rm_so));
    } else {
        out = number(rc ? 0 : uutf8_count(text, (int)m[0].rm_eo));
    }
    regfree(&re);
    free(whole);
    return out;
}

// --- the expression, loosest first ---------------------------------------------
//
// `live` 0: read, but not worked out -- the side of `|` or `&` that does not
// count, where a division by zero is no error.

static char *either(int live);

static char *operand(int live) {
    if (!*g_args) die(EX_SYNTAX, "something is missing after '%s'", last());
    if (next_is("+")) {
        if (!*g_args) die(EX_SYNTAX, "something is missing after '+'");
        const char *word = *g_args++;
        return copy(word, strlen(word));
    }
    if (next_is("(")) {
        if (++g_depth > DEPTH_MAX) die(EX_SYNTAX, "more than %d parentheses inside one another", DEPTH_MAX);
        char *v = either(live);
        if (!next_is(")")) {
            if (*g_args) die(EX_SYNTAX, "')' was expected, not '%s'", *g_args);
            die(EX_SYNTAX, "')' is missing after '%s'", last());
        }
        g_depth--;
        return v;
    }
    if (next_is(")")) die(EX_SYNTAX, "unexpected ')'");
    const char *word = *g_args++;
    return copy(word, strlen(word));
}

static char *function(int live) {
    char *v, *a, *b, *c;
    if (next_is("match")) {
        a = operand(live);
        b = operand(live);
        v = live ? match(a, b) : copy("", 0);
    } else if (next_is("length")) {
        a = operand(live);
        b = 0;
        v = number(uutf8_count(a, -1));
    } else if (next_is("index")) {
        a = operand(live);
        b = operand(live);
        v = number(find_any(a, b));
    } else if (next_is("substr")) {
        a = operand(live);
        b = operand(live);
        c = operand(live);
        // Anything that is no number is nothing, as in GNU's.
        v = looks_like_number(b) && looks_like_number(c) ? substring(a, value(b), value(c)) : copy("", 0);
        free(c);
    } else {
        return operand(live);
    }
    free(a);
    free(b);
    return v;
}

static char *matched(int live) {
    char *l = function(live);
    while (next_is(":")) {
        char *r = function(live), *v = live ? match(l, r) : copy("", 0);
        free(l);
        free(r);
        l = v;
    }
    return l;
}

static char *arithmetic(char *l, char *r, char op, int live) {
    int64_t v = 0;
    if (live) {
        int64_t a = value(l), b = value(r);
        int over = 0;
        if ((op == '/' || op == '%') && !b) die(EX_SYNTAX, "division by zero");
        if (op == '+') over = __builtin_add_overflow(a, b, &v);
        else if (op == '-') over = __builtin_sub_overflow(a, b, &v);
        else if (op == '*') over = __builtin_mul_overflow(a, b, &v);
        else if (b == -1) over = op == '/' && __builtin_sub_overflow((int64_t)0, a, &v);   // INT64_MIN / -1 traps
        else v = op == '/' ? a / b : a % b;
        if (over) die(EX_FAILED, "%s %c %s is too large", l, op, r);
    }
    free(l);
    free(r);
    return number(v);
}

static char *product(int live) {
    char *l = matched(live);
    for (;;) {
        char op = next_is("*") ? '*' : next_is("/") ? '/' : next_is("%") ? '%' : 0;
        if (!op) return l;
        l = arithmetic(l, matched(live), op, live);
    }
}

static char *sum(int live) {
    char *l = product(live);
    for (;;) {
        char op = next_is("+") ? '+' : next_is("-") ? '-' : 0;
        if (!op) return l;
        l = arithmetic(l, product(live), op, live);
    }
}

static char *comparison(int live) {
    static const struct { const char *word; int less, same, more; } OPS[] = {
        { "<", 1, 0, 0 }, { "<=", 1, 1, 0 }, { "=", 0, 1, 0 }, { "==", 0, 1, 0 },
        { "!=", 1, 0, 1 }, { ">=", 0, 1, 1 }, { ">", 0, 0, 1 },
    };
    char *l = sum(live);
    for (;;) {
        unsigned i = 0, n = sizeof OPS / sizeof OPS[0];
        while (i < n && !next_is(OPS[i].word)) i++;
        if (i == n) return l;
        char *r = sum(live);
        int d = 0;
        if (live && looks_like_number(l) && looks_like_number(r)) {
            int64_t a = value(l), b = value(r);
            d = a < b ? -1 : a > b;
        } else if (live) {
            d = strcoll(l, r);
        }
        free(l);
        free(r);
        l = number(d < 0 ? OPS[i].less : d > 0 ? OPS[i].more : OPS[i].same);
    }
}

static char *both(int live) {
    char *l = comparison(live);
    while (next_is("&")) {
        int no = is_null(l);
        char *r = comparison(live && !no);
        if (no || is_null(r)) { free(l); l = number(0); }
        free(r);
    }
    return l;
}

static char *either(int live) {
    char *l = both(live);
    while (next_is("|")) {
        int no = is_null(l);
        char *r = both(live && no);
        if (!no) { free(r); continue; }
        free(l);
        l = r;
        if (is_null(l)) { free(l); l = number(0); }
    }
    return l;
}

int main(int argc, char **argv) {
    // No option table: -5 and -- are part of an expression.
    if (argc == 2 && !strcmp(argv[1], "--help")) { uargs_help(&PROG); return 0; }
    g_args = argv + 1;
    if (*g_args && !strcmp(*g_args, "--")) g_args++;
    if (!*g_args) return uargs_error(&PROG, "no EXPRESSION given");
    char *v = either(1);
    if (*g_args) die(EX_SYNTAX, "unexpected '%s'", *g_args);
    int status = is_null(v) ? EX_NULL : 0;
    if (puts(v) == EOF || fflush(stdout) == EOF) die(EX_FAILED, "%s", strerror(errno));
    free(v);
    return status;
}
