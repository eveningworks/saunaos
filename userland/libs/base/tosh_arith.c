// $(( )): C's integer expressions, on intmax_t, as POSIX has them -- the
// operators from `?:` and the assignments down to unary `! ~ - +`, and no
// `++`, which dash refuses too. The `$`s are expanded before this runs;
// a bare NAME is a variable, unset 0.
//
// Precedence climbing over one table. `dead` is on where the value will
// not be used -- the right of `0 &&`, the branch `?:` did not take -- and
// there nothing is assigned and nothing divides by zero.
#include "base/tosh_internal.h"
#include "knum.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

struct ar { struct tosh *sh; const char *whole, *p; int bad, depth; };

static void fail(struct ar *a, const char *why) {
    if (a->bad) return;
    a->bad = 1;
    tosh_say(a->sh, "arithmetic: ", why, " in `", a->whole, "`");
}

enum { O_OROR = 1, O_ANDAND, O_OR, O_XOR, O_AND, O_EQ, O_NE, O_LE, O_GE, O_LT, O_GT,
       O_SHL, O_SHR, O_ADD, O_SUB, O_MUL, O_DIV, O_MOD };

static const struct { char s[3]; int op, prec; } BIN[] = {   // longest first
    { "||", O_OROR, 1 }, { "&&", O_ANDAND, 2 }, { "==", O_EQ, 6 }, { "!=", O_NE, 6 },
    { "<<", O_SHL, 8 }, { ">>", O_SHR, 8 }, { "<=", O_LE, 7 }, { ">=", O_GE, 7 },
    { "<", O_LT, 7 }, { ">", O_GT, 7 }, { "|", O_OR, 3 }, { "^", O_XOR, 4 }, { "&", O_AND, 5 },
    { "+", O_ADD, 9 }, { "-", O_SUB, 9 }, { "*", O_MUL, 10 }, { "/", O_DIV, 10 }, { "%", O_MOD, 10 },
};

static void blanks(struct ar *a) { while (isspace((unsigned char)*a->p)) a->p++; }

// The operator in front: its table row and length, -1 for none.
static int binary(struct ar *a, int *len) {
    blanks(a);
    for (int i = 0; i < (int)(sizeof BIN / sizeof BIN[0]); i++) {
        size_t n = strlen(BIN[i].s);
        if (strncmp(a->p, BIN[i].s, n) == 0) { *len = (int)n; return i; }
    }
    return -1;
}

// In unsigned, so an overflow wraps rather than being undefined.
static intmax_t apply(struct ar *a, int op, intmax_t l, intmax_t r, int dead) {
    uintmax_t x = (uintmax_t)l, y = (uintmax_t)r;
    switch (op) {
    case O_OR:  return l | r;
    case O_XOR: return l ^ r;
    case O_AND: return l & r;
    case O_EQ:  return l == r;
    case O_NE:  return l != r;
    case O_LE:  return l <= r;
    case O_GE:  return l >= r;
    case O_LT:  return l < r;
    case O_GT:  return l > r;
    case O_SHL: return (intmax_t)(x << (y & 63));
    case O_SHR: return l >> (y & 63);
    case O_ADD: return (intmax_t)(x + y);
    case O_SUB: return (intmax_t)(x - y);
    case O_MUL: return (intmax_t)(x * y);
    default:    break;
    }
    if (r == 0) { if (!dead) fail(a, "division by zero"); return 0; }
    if (r == -1) return op == O_DIV ? (intmax_t)(0 - x) : 0;   // INTMAX_MIN / -1 traps
    return op == O_DIV ? l / r : l % r;
}

static intmax_t assign(struct ar *a, int dead);

static intmax_t number(struct ar *a, const char *s, const char **end) {
    char *e;
    errno = 0;
    intmax_t v = strtoimax(s, &e, 0);
    if (e == s || isalnum((unsigned char)*e) || *e == '_') { fail(a, "not a number"); e = (char *)s; }
    *end = e;
    return v;
}

static intmax_t value_of(struct ar *a, const char *name, int dead) {
    const char *v = tosh_var_get(a->sh, name), *e;
    if (dead) return 0;
    if (!v && (a->sh->opts & TOSH_O_NOUNSET)) { fail(a, "a variable that is not set"); return 0; }
    while (v && isspace((unsigned char)*v)) v++;
    if (!v || !*v) return 0;
    intmax_t n = number(a, v, &e);
    while (isspace((unsigned char)*e)) e++;
    if (*e) fail(a, "a variable that is not a number");
    return n;
}

static intmax_t unary(struct ar *a, int dead) {
    if (a->bad) return 0;
    if (++a->depth > 500) { fail(a, "nested too deeply"); return 0; }
    blanks(a);
    char c = *a->p;
    intmax_t v = 0;
    if (c == '(') {
        a->p++;
        v = assign(a, dead);
        blanks(a);
        if (*a->p == ')') a->p++; else fail(a, "a `)` is missing");
    } else if (c == '!' || c == '~' || c == '-' || c == '+') {
        a->p++;
        v = unary(a, dead);
        v = c == '!' ? !v : c == '~' ? ~v : c == '-' ? (intmax_t)(0 - (uintmax_t)v) : v;
    } else if (isdigit((unsigned char)c)) {
        v = number(a, a->p, &a->p);
    } else if (tosh_valid_name(a->p, 1)) {
        int n = 1;
        while (tosh_valid_name(a->p, n + 1)) n++;
        char *name = tosh_dup_n(a->p, (size_t)n);
        a->p += n;
        if (name) v = value_of(a, name, dead); else fail(a, "out of memory");
        free(name);
    } else {
        fail(a, c ? "expected a number or a name" : "it ends too early");
    }
    a->depth--;
    return v;
}

static intmax_t climb(struct ar *a, int prec, int dead) {
    intmax_t l = unary(a, dead);
    for (int len, i; !a->bad && (i = binary(a, &len)) >= 0 && BIN[i].prec >= prec;) {
        a->p += len;
        int op = BIN[i].op;
        if (op == O_OROR) l = climb(a, 2, dead || l) || l;
        else if (op == O_ANDAND) { intmax_t r = climb(a, 3, dead || !l); l = l && r; }
        else l = apply(a, op, l, climb(a, BIN[i].prec + 1, dead), dead);
    }
    return l;
}

static intmax_t ternary(struct ar *a, int dead) {
    intmax_t c = climb(a, 1, dead);
    blanks(a);
    if (a->bad || *a->p != '?') return c;
    a->p++;
    if (++a->depth > 500) { fail(a, "nested too deeply"); return 0; }
    intmax_t x = assign(a, dead || !c);
    blanks(a);
    if (*a->p != ':') { fail(a, "a `:` is missing"); return 0; }
    a->p++;
    intmax_t y = ternary(a, dead || c);
    a->depth--;
    return c ? x : y;
}

// NAME = value, NAME op= value, or anything below.
static intmax_t assign(struct ar *a, int dead) {
    blanks(a);
    int n = 0;
    while (tosh_valid_name(a->p, n + 1)) n++;
    if (!n) return ternary(a, dead);
    const char *start = a->p;
    a->p += n;
    int len = 0, op = 0, i = binary(a, &len);
    if (i >= 0 && a->p[len] == '=' && BIN[i].prec != 6 && BIN[i].prec != 7 && BIN[i].prec > 2) {
        op = BIN[i].op;
        a->p += len;
    }
    if (*a->p != '=' || a->p[1] == '=') { a->p = start; return ternary(a, dead); }
    a->p++;
    if (++a->depth > 500) { fail(a, "nested too deeply"); return 0; }
    char *name = tosh_dup_n(start, (size_t)n);
    if (!name) { fail(a, "out of memory"); return 0; }
    intmax_t v = assign(a, dead);
    if (op && !a->bad) v = apply(a, op, value_of(a, name, dead), v, dead);
    a->depth--;
    if (!a->bad && !dead) {
        char num[24];
        k_itoa((long)v, num, sizeof num);
        if (!tosh_var_set(a->sh, name, num, 0)) a->bad = 1;
    }
    free(name);
    return v;
}

int tosh_arith(struct tosh *sh, const char *s, intmax_t *out) {
    struct ar a = { .sh = sh, .whole = s, .p = s };
    *out = 0;
    blanks(&a);
    if (!*a.p) return 1;      // `$(( ))` is 0, as in bash
    *out = assign(&a, 0);
    blanks(&a);
    if (!a.bad && *a.p) fail(&a, "something after the expression");
    return !a.bad;
}
