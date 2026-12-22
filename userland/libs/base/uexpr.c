// See uexpr.h. Recursive descent, one function per precedence level.
#include "base/uexpr.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define UEXPR_WHOLE 1e15     // past it a double no longer holds every digit
#define UEXPR_SMALL 1e-6     // under it ten decimals show too few of them
#define UEXPR_DEPTH 64       // parentheses and unary minuses nested
#define UEXPR_DIGITS 17      // a literal's digits, before and after the point

struct parse {
    const char *s;
    const double *ans;
    int ops;      // binary operators read: none means "not a sum"
    int depth;
    int names;    // functions, constants and !: the Calculator's question
    enum uexpr_angle angle;
    int pct;      // what was just read is a lone percent ("15%"): expr() asks
    enum uexpr_result bad;   // the first thing wrong
};

static double fail(struct parse *p, enum uexpr_result why) {
    if (!p->bad) p->bad = why;
    return 0;
}

// A step's answer: past a double is an error HERE, or 1/10^400 would be 0.
static double fin(struct parse *p, double v) { return isfinite(v) ? v : fail(p, UEXPR_RANGE); }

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
    if (*p->s != 'E') return mant / scale;
    p->s++;
    int neg = *p->s == '-', e = 0, n = 0;
    if (neg || *p->s == '+') p->s++;
    for (; *p->s >= '0' && *p->s <= '9' && n < 4; n++) e = e * 10 + (*p->s++ - '0');
    if (!n) return fail(p, UEXPR_SYNTAX);
    // In one operation while 10^k is exact, so 1.5E-3 is 0.0015 to the bit.
    int k = neg ? -e : e;
    for (double t = scale; t > 1; t /= 10) k--;
    if (mant == 0) return 0;   // 10^999 is infinite, and 0 of it no number
    if (k >= 0) return fin(p, mant * pow(10, k));
    return k >= -300 ? mant / pow(10, -k) : mant / 1e300 / pow(10, -k - 300);
}

// x a whole turn's worth of quarter turns and what is left of it, so that
// sin(180) is 0 and cos(60) a half to the digit.
static double trig(struct parse *p, char f, double x) {
    double s, c;
    if (p->angle == UEXPR_DEGREES) {
        int q;
        double r = remquo(x, 90, &q) * (M_PI / 180), sr = sin(r), cr = cos(r);
        q &= 3;
        s = q == 0 ? sr : q == 1 ? cr : q == 2 ? -sr : -cr;
        c = q == 0 ? cr : q == 1 ? -sr : q == 2 ? -cr : sr;
    } else {
        // x itself is only as near a multiple of pi as its last bit.
        // Capped: past 10^15 that would be every sine there is.
        double noise = fmin(fabs(x) * 0x1p-52, 1e-9);
        s = sin(x);
        c = cos(x);
        if (fabs(x) > 1 && fabs(s) < noise) s = 0;
        if (fabs(x) > 1 && fabs(c) < noise) c = 0;
    }
    if (f == 's') return s;
    if (f == 'c') return c;
    return c == 0 ? fail(p, UEXPR_DOMAIN) : s / c;
}

// The whole number x is a last bit or two from, else x: the cube root of 64
// comes out a bit under 4, and shows as 4.
static double near_whole(double x) {
    double n = round(x);
    return fabs(x - n) <= fabs(x) * 0x1p-50 ? n : x;
}

static double call(struct parse *p, const char *f, double x) {
    double turn = p->angle == UEXPR_DEGREES ? 180 / M_PI : 1;
    if (!strcmp(f, "abs")) return fabs(x);
    if (!strcmp(f, "cbrt")) return cbrt(x);
    if (!strcmp(f, "atan")) return atan(x) * turn;
    if (!strcmp(f, "sqrt")) return x < 0 ? fail(p, UEXPR_DOMAIN) : sqrt(x);
    if (!strcmp(f, "ln")) return x <= 0 ? fail(p, UEXPR_DOMAIN) : log(x);
    if (!strcmp(f, "log")) return x <= 0 ? fail(p, UEXPR_DOMAIN) : log10(x);
    if (f[0] == 'a') {
        x = fabs(x) > 1 ? near_whole(x) : x;
        if (fabs(x) > 1) return fail(p, UEXPR_DOMAIN);
        return (f[1] == 's' ? asin(x) : acos(x)) * turn;
    }
    return trig(p, f[0], x);
}

static double bracket(struct parse *p);

static double name(struct parse *p) {
    static const char *const FUNCS[] = { "sqrt", "cbrt", "abs", "ln", "log", "sin", "cos", "tan", "asin", "acos", "atan" };
    size_t n = strspn(p->s, "abcdefghijklmnopqrstuvwxyz");
    const char *w = p->s;
    p->s += n;
    if (n == 2 && !memcmp(w, "pi", 2)) return M_PI;
    if (n == 1 && *w == 'e') return M_E;
    for (size_t i = 0; i < sizeof FUNCS / sizeof FUNCS[0]; i++) {
        if (strlen(FUNCS[i]) != n || memcmp(w, FUNCS[i], n) || *p->s != '(') continue;
        double x = bracket(p);
        p->ops++;
        return p->bad ? 0 : call(p, FUNCS[i], x);
    }
    return fail(p, UEXPR_SYNTAX);
}

static double factorial(struct parse *p, double n) {
    n = near_whole(n);
    if (n < 0 || n != floor(n)) return fail(p, UEXPR_DOMAIN);
    if (n > 170) return fail(p, UEXPR_RANGE);
    double r = 1;
    for (int i = 2; i <= (int)n; i++) r *= i;
    return r;
}

static double primary(struct parse *p) {
    skip_ws(p);
    if (*p->s == UEXPR_ANS && p->ans) { p->s++; return *p->ans; }
    if (p->names && *p->s >= 'a' && *p->s <= 'z') return name(p);
    return *p->s == '(' ? bracket(p) : number(p);
}

static double bracket(struct parse *p) {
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
    for (skip_ws(p); !p->bad && (*p->s == '%' || (*p->s == '!' && p->names)); skip_ws(p)) {
        p->pct = *p->s++ == '%';
        b = p->pct ? b / 100 : factorial(p, b);
    }
    if (p->bad || *p->s != '^') return b;
    p->s++;
    p->ops++;
    double e = unary(p);   // right to left: 2^3^2 is 2^9
    p->pct = 0;
    if (p->bad) return 0;
    if (b == 0 && e < 0) return fail(p, UEXPR_DIVZERO);
    if (b < 0) e = near_whole(e);
    // By squaring where that is exact longest; the range FIRST, as casting a
    // double past int64_t's is undefined.
    if (e >= -1024 && e <= 1024 && e == (double)(int64_t)e) {
        double r = ipow(b, (int64_t)e);
        if (e >= 0 || r != 0) return fin(p, r);   // 0: b^-e overflowed on the way
    }
    if (b < 0 && e != floor(e)) return fail(p, UEXPR_DOMAIN);
    return fin(p, pow(b, e));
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
        v = fin(p, op == '*' ? v * r : v / r);
    }
    return v;
}

// Added up with nothing lost: whole, and small enough for a double to hold.
static int exact(double x) { return fabs(x) <= 0x1p53 && x == floor(x); }

static double expr(struct parse *p) {
    double v = term(p);
    double peak = fabs(v);   // the largest so far: its last bits are the sum's noise
    int whole = exact(v);    // ...and there is none while every term is exact
    for (;;) {
        skip_ws(p);
        if (p->bad || (*p->s != '+' && *p->s != '-')) return v;
        int minus = *p->s++ == '-';
        p->ops++;
        double r = term(p);
        if (p->pct) r *= v;   // a lone percent: of the sum so far
        p->pct = 0;
        v = fin(p, minus ? v - r : v + r);
        peak = fmax(peak, fmax(fabs(r), fabs(v)));
        whole = whole && exact(r) && exact(v);
        // This very step has to have cancelled: 10^15-999999999999999-0.7 is 0.3.
        if (!whole && fabs(v) < peak * 0x1p-51 && fabs(v) < fabs(r) * 0x1p-40) v = 0;
        if (v == 0) {   // nothing left for the next term to be noise beside
            peak = 0;
            whole = 1;
        }
    }
}

static enum uexpr_result work_out(struct parse *p, double *out) {
    double v = expr(p);
    skip_ws(p);
    if (*p->s == '=') { p->s++; skip_ws(p); }
    if (p->bad) return p->bad;
    if (*p->s) return UEXPR_SYNTAX;
    if (!isfinite(v)) return UEXPR_RANGE;
    if (out) *out = v;
    return UEXPR_OK;
}

enum uexpr_result uexpr_calc(const char *s, const double *ans, enum uexpr_angle angle, double *out) {
    if (!s) return UEXPR_SYNTAX;
    struct parse p = { .s = s, .ans = ans, .names = 1, .angle = angle };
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

// With no exponent; `v` below 10^15.
static void plain(double v, char *out, size_t cap) {
    char buf[40];
    int n = 0;
    int neg = v < 0;
    if (neg) v = -v;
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

void uexpr_format(double v, char *out, size_t cap) {
    if (!out || !cap) return;
    out[0] = '\0';
    if (!isfinite(v)) v = 0;   // neither question hands over one
    double a = fabs(v);
    if (a == 0 || (a >= UEXPR_SMALL && a < UEXPR_WHOLE)) { plain(v, out, cap); return; }
    // printf rounds the digits right, whatever the exponent; only its form is
    // not a person's: "1.5000000000e-11".
    char t[40];
    snprintf(t, sizeof t, "%.10e", v);
    char *e = strchr(t, 'e');
    if (!e) return;
    int k = 0;
    for (const char *d = e + 2; *d; d++) k = k * 10 + (*d - '0');
    int neg = e[1] == '-';
    while (e[-1] == '0') e--;
    if (e[-1] < '0' || e[-1] > '9') e--;   // the mark, whichever the locale's is
    *e = '\0';
    for (char *d = t; *d; d++)
        if (*d == ',') *d = '.';
    snprintf(out, cap, "%sE%s%d", t, neg ? "-" : "", k);
}
