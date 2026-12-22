// See uexpr.h. Recursive descent, one function per precedence level.
#include "base/uexpr.h"
#include <stdint.h>

#define UEXPR_LIMIT 1e15     // past it a double no longer holds every digit
#define UEXPR_DEPTH 64       // parentheses and unary minuses nested
#define UEXPR_DIGITS 17      // a literal's digits, before and after the point

struct parse {
    const char *s;
    const double *ans;
    int ops;      // binary operators read: none means "not a sum"
    int depth;
    int pct;      // what was just read is a lone percent ("15%"): expr() asks
    enum uexpr_result bad;   // the first thing wrong
};

static double fail(struct parse *p, enum uexpr_result why) {
    if (!p->bad) p->bad = why;
    return 0;
}

static void skip_ws(struct parse *p) {
    while (*p->s == ' ' || *p->s == '\t') p->s++;
}

static double expr(struct parse *p);
static double unary(struct parse *p);

// A literal, as mantissa / 10^k -- one correctly rounded division while
// the mantissa fits 2^53 -- rather than adding up 0.1s.
static double number(struct parse *p) {
    double mant = 0, scale = 1;
    int digits = 0;
    while (*p->s >= '0' && *p->s <= '9') {
        mant = mant * 10 + (*p->s++ - '0');
        digits++;
    }
    if (*p->s == '.') {
        p->s++;
        while (*p->s >= '0' && *p->s <= '9') {
            mant = mant * 10 + (*p->s++ - '0');
            scale *= 10;
            digits++;
        }
    }
    if (!digits || digits > UEXPR_DIGITS) return fail(p, UEXPR_SYNTAX);
    return mant / scale;
}

static double primary(struct parse *p) {
    skip_ws(p);
    if (*p->s == UEXPR_ANS && p->ans) { p->s++; return *p->ans; }
    if (*p->s != '(') return number(p);
    p->s++;
    if (++p->depth > UEXPR_DEPTH) return fail(p, UEXPR_SYNTAX);
    double v = expr(p);
    p->depth--;
    skip_ws(p);
    if (*p->s != ')') return fail(p, UEXPR_SYNTAX);
    p->s++;
    return v;
}

// b^e for a whole e, by squaring.
static double ipow(double b, int64_t e) {
    int neg = e < 0;
    uint64_t n = (uint64_t)(neg ? -e : e);
    double r = 1;
    while (n) {
        if (n & 1) r *= b;
        b *= b;
        n >>= 1;
    }
    return neg ? 1 / r : r;
}

static double power(struct parse *p) {
    double b = primary(p);
    p->pct = 0;   // set by a parenthesis' inside, which is not this one's
    for (skip_ws(p); !p->bad && *p->s == '%'; skip_ws(p)) {
        p->s++;
        b /= 100;
        p->pct = 1;
    }
    if (p->bad || *p->s != '^') return b;
    p->s++;
    p->ops++;
    double e = unary(p);   // right to left: 2^3^2 is 2^9
    p->pct = 0;
    if (p->bad) return 0;
    // The range FIRST: casting a double past int64_t's (or a NaN) is undefined.
    if (!(e >= -1024 && e <= 1024) || e != (double)(int64_t)e) return fail(p, UEXPR_POWER);
    if (b == 0 && e < 0) return fail(p, UEXPR_DIVZERO);
    return ipow(b, (int64_t)e);
}

static double unary(struct parse *p) {
    skip_ws(p);
    if (*p->s != '-' && *p->s != '+') return power(p);
    int neg = *p->s++ == '-';
    if (++p->depth > UEXPR_DEPTH) return fail(p, UEXPR_SYNTAX);
    double v = unary(p);
    p->depth--;
    return neg ? -v : v;
}

// '*' or '/', the UTF-8 '×' and '÷' as the same, consumed; 0 for none.
static int mul_op(struct parse *p) {
    skip_ws(p);
    const unsigned char *u = (const unsigned char *)p->s;
    if (u[0] == '*' || u[0] == '/') { p->s++; return u[0]; }
    if (u[0] == 0xC3 && u[1] == 0x97) { p->s += 2; return '*'; }
    if (u[0] == 0xC3 && u[1] == 0xB7) { p->s += 2; return '/'; }
    return 0;
}

static double term(struct parse *p) {
    double v = unary(p);
    int op;
    while (!p->bad && (op = mul_op(p))) {
        p->ops++;
        double r = unary(p);
        p->pct = 0;   // 200*15% is no lone percent
        if (p->bad) return 0;
        if (op == '/' && r == 0) return fail(p, UEXPR_DIVZERO);
        v = op == '*' ? v * r : v / r;
    }
    return v;
}

static double expr(struct parse *p) {
    double v = term(p);
    for (;;) {
        skip_ws(p);
        if (p->bad || (*p->s != '+' && *p->s != '-')) return v;
        int minus = *p->s++ == '-';
        p->ops++;
        double r = term(p);
        if (p->pct) r *= v;   // a lone percent: of the sum so far
        p->pct = 0;
        v = minus ? v - r : v + r;
    }
}

static enum uexpr_result work_out(struct parse *p, double *out) {
    double v = expr(p);
    skip_ws(p);
    if (*p->s == '=') { p->s++; skip_ws(p); }
    if (p->bad) return p->bad;
    if (*p->s) return UEXPR_SYNTAX;
    if (!(v > -UEXPR_LIMIT && v < UEXPR_LIMIT)) return UEXPR_RANGE;   // NaN fails both
    if (out) *out = v;
    return UEXPR_OK;
}

enum uexpr_result uexpr_calc(const char *s, const double *ans, double *out) {
    if (!s) return UEXPR_SYNTAX;
    struct parse p = { .s = s, .ans = ans };
    return work_out(&p, out);
}

int uexpr_eval(const char *s, double *out) {
    if (!s) return 0;
    struct parse p = { .s = s };
    double v;
    if (work_out(&p, &v) != UEXPR_OK || !p.ops) return 0;
    if (out) *out = v;
    return 1;
}

void uexpr_format(double v, char *out, size_t cap) {
    if (!out || !cap) return;
    char buf[40];
    int n = 0;
    int neg = v < 0;
    if (neg) v = -v;
    if (!(v < UEXPR_LIMIT)) v = 0;   // uexpr_eval() never hands over one
    uint64_t ip = (uint64_t)v;
    double frac = v - (double)ip;
    // THE DECIMALS A DOUBLE HOLDS AT THIS SIZE: about 15 significant
    // digits in all, so 0.1+0.2 shows 0.3 and not its last bit.
    int idig = 1;
    for (uint64_t t = ip; t >= 10; t /= 10) idig++;
    int dec = 15 - idig;
    if (dec > 10) dec = 10;
    if (dec < 0) dec = 0;
    uint64_t scale = 1;
    for (int i = 0; i < dec; i++) scale *= 10;
    uint64_t fd = (uint64_t)(frac * (double)scale + 0.5);
    if (fd >= scale) { ip++; fd -= scale; }
    while (dec > 0 && fd % 10 == 0) { fd /= 10; dec--; }
    if (!ip && !fd) neg = 0;

    char rev[24];
    int r = 0;
    do { rev[r++] = (char)('0' + ip % 10); ip /= 10; } while (ip);
    if (neg) buf[n++] = '-';
    while (r) buf[n++] = rev[--r];
    if (dec) {
        buf[n++] = '.';
        for (int i = dec - 1; i >= 0; i--) {
            uint64_t d = fd;
            for (int k = 0; k < i; k++) d /= 10;
            buf[n++] = (char)('0' + d % 10);
        }
    }
    buf[n] = '\0';
    size_t i = 0;
    for (; i + 1 < cap && buf[i]; i++) out[i] = buf[i];
    out[i] = '\0';
}
