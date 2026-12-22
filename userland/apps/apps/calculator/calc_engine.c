// The sum being typed; see calc_engine.h.
#include "apps/apps/calculator/calc_engine.h"
#include "base/ugrow.h"
#include "base/unum.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NUM_DIGITS 15   // a double holds these exactly; uexpr takes 17

#define MINUS "\xE2\x88\x92"   // U+2212, as wide as the plus

static int is_op(char c)    { return c == '+' || c == '-' || c == '*' || c == '/' || c == '^'; }
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int in_num(char c)   { return is_digit(c) || c == '.'; }
// Ends an operand: what may be followed by an operator.
static int ends(char c)     { return in_num(c) || c == ')' || c == '%' || c == UEXPR_ANS; }

// Is the '-' at `i` a sign, not a subtraction?
static int is_sign(const char *e, int i) {
    return e[i] == '-' && (i == 0 || is_op(e[i - 1]) || e[i - 1] == '(');
}

static char last(const struct calc *c) { return c->len ? c->expr[c->len - 1] : 0; }

static int room(struct calc *c, int more) { return UGROW(c->expr, c->cap, c->len + more + 1); }

static void put(struct calc *c, char ch) {
    if (!room(c, 1)) return;
    c->expr[c->len++] = ch;
    c->expr[c->len] = '\0';
}

static void cut(struct calc *c, int len) {
    c->len = len;
    c->expr[len] = '\0';
}

static int set(struct calc *c, const char *s) {
    int n = (int)strlen(s);
    if (!UGROW(c->expr, c->cap, n + 1)) return 0;
    memcpy(c->expr, s, (size_t)n + 1);
    c->len = n;
    return 1;
}

int calc_init(struct calc *c) {
    memset(c, 0, sizeof *c);
    return set(c, "");
}

void calc_free(struct calc *c) {
    free(c->expr);
    memset(c, 0, sizeof *c);
}

static void clear(struct calc *c) {
    cut(c, 0);
    c->done = 0;
    c->result = UEXPR_OK;
}

// The answer becomes the start of a new sum. 0 when there is none (an error).
static int carry_on(struct calc *c) {
    if (!c->done) return 1;
    if (c->result != UEXPR_OK) return 0;
    double v = c->value;
    clear(c);
    c->ans = v;
    put(c, UEXPR_ANS);
    return 1;
}

// Room for a number or a bracket: after an answer a new sum, after an
// operand a times.
static void open_operand(struct calc *c) {
    if (c->done) clear(c);
    char l = last(c);
    if (l == ')' || l == '%' || l == UEXPR_ANS) put(c, '*');
}

// Where the number being typed starts, `len` when none is.
static int num_start(const struct calc *c) {
    int i = c->len;
    while (i > 0 && in_num(c->expr[i - 1])) i--;
    return i;
}

static void digit(struct calc *c, char d) {
    open_operand(c);
    int at = num_start(c), digits = 0;
    for (int i = at; i < c->len; i++) digits += is_digit(c->expr[i]);
    if (digits >= NUM_DIGITS) return;
    if (c->len - at == 1 && c->expr[at] == '0') cut(c, at);   // 05 is 5
    put(c, d);
}

static void point(struct calc *c) {
    open_operand(c);
    int at = num_start(c);
    for (int i = at; i < c->len; i++)
        if (c->expr[i] == '.') return;
    if (at == c->len) put(c, '0');
    put(c, '.');
}

static void op(struct calc *c, char o) {
    if (!carry_on(c)) return;
    if (o == '-' && (!c->len || last(c) == '(' || (is_op(last(c)) && last(c) != '-' && last(c) != '+'))) {
        put(c, '-');   // a sign: at the start, in a bracket, after × ÷ ^
        return;
    }
    if (o == '-' && is_sign(c->expr, c->len - 1)) return;   // one is enough
    int n = c->len;
    while (n > 0 && is_op(c->expr[n - 1])) n--;
    if (n > 0 && c->expr[n - 1] == '(') return;   // nothing in the bracket yet to join
    cut(c, n);
    if (!n) put(c, '0');
    put(c, o);
}

// Where the last operand starts: a number, the answer or a bracket, with
// its percents.
static int operand_start(const struct calc *c) {
    int i = c->len;
    while (i > 0 && c->expr[i - 1] == '%') i--;
    if (i > 0 && c->expr[i - 1] == ')') {
        int depth = 0;
        do {
            i--;
            depth += c->expr[i] == ')' ? 1 : c->expr[i] == '(' ? -1 : 0;
        } while (i > 0 && depth);
        return i;
    }
    if (i > 0 && c->expr[i - 1] == UEXPR_ANS) return i - 1;
    while (i > 0 && in_num(c->expr[i - 1])) i--;
    return i;
}

static void turn_sign(struct calc *c) {
    if (!carry_on(c)) return;
    if (c->len == 1 && last(c) == UEXPR_ANS) {
        c->ans = c->ans == 0 ? 0 : -c->ans;
        return;
    }
    if (c->len && is_sign(c->expr, c->len - 1)) { cut(c, c->len - 1); return; }
    int at = ends(last(c)) ? operand_start(c) : c->len;
    if (at > 0 && is_sign(c->expr, at - 1)) {
        memmove(c->expr + at - 1, c->expr + at, (size_t)(c->len - at + 1));
        c->len--;
    } else if (room(c, 1)) {
        memmove(c->expr + at + 1, c->expr + at, (size_t)(c->len - at + 1));
        c->expr[at] = '-';
        c->len++;
    }
}

static int depth_of(const struct calc *c) {
    int d = 0;
    for (int i = 0; i < c->len; i++) d += c->expr[i] == '(' ? 1 : c->expr[i] == ')' ? -1 : 0;
    return d;
}

static void back(struct calc *c) {
    if (c->done) { c->done = 0; c->result = UEXPR_OK; return; }
    if (last(c) == UEXPR_ANS) {   // its digits, less the last
        char *plain = calc_plain(c);
        if (!plain) return;
        set(c, plain);
        free(plain);
    }
    if (c->len) cut(c, c->len - 1);
}

static int equals(struct calc *c) {
    if (c->done) return 0;
    int n = c->len;
    while (n > 0 && (is_op(c->expr[n - 1]) || c->expr[n - 1] == '(')) n--;
    cut(c, n);
    if (!n) return 0;
    for (int d = depth_of(c); d > 0; d--) put(c, ')');
    c->result = uexpr_calc(c->expr, &c->ans, &c->value);
    c->done = 1;
    if (c->result != UEXPR_OK) return 0;
    for (int i = 0; i < c->len; i++)
        if (c->expr[i] == '%' || (is_op(c->expr[i]) && !is_sign(c->expr, i))) return 1;
    return 0;
}

int calc_input(struct calc *c, char key) {
    if (is_digit(key)) digit(c, key);
    else if (is_op(key)) op(c, key);
    else switch (key) {
    case '.': point(c); break;
    case '%':
        if (carry_on(c) && ends(last(c)) && last(c) != '%') put(c, '%');
        break;
    case '(':
        open_operand(c);
        if (in_num(last(c))) put(c, '*');
        put(c, '(');
        break;
    case ')':
        if (!c->done && depth_of(c) > 0 && ends(last(c))) put(c, ')');
        break;
    case 's': turn_sign(c); break;
    case 'B': back(c); break;
    case 'C': clear(c); break;
    case '=': return equals(c);
    }
    return 0;
}

int calc_recall(struct calc *c, const char *expr, double value) {
    if (!set(c, expr)) return 0;
    c->done = 1;
    c->result = UEXPR_OK;
    c->value = value;
    return 1;
}

// --- as text --------------------------------------------------------------------

// -3 to a power needs its bracket: -3^2 is -9.
static int needs_bracket(const char *e, int i, double ans) { return ans < 0 && e[i + 1] == '^'; }

struct str { char *s; int len, cap; };

static int add(struct str *o, const char *t) {
    int n = (int)strlen(t);
    if (!UGROW(o->s, o->cap, o->len + n + 1)) return 0;
    memcpy(o->s + o->len, t, (size_t)n + 1);
    o->len += n;
    return 1;
}

char *calc_plain(const struct calc *c) {
    struct str o = { 0 };
    int ok = add(&o, "");
    for (int i = 0; ok && i < c->len; i++) {
        char t[CALC_SHOW_MAX] = { c->expr[i], 0 };
        int br = c->expr[i] == UEXPR_ANS && needs_bracket(c->expr, i, c->ans);
        if (c->expr[i] == UEXPR_ANS) uexpr_format(c->ans, t, sizeof t);
        ok = (!br || add(&o, "(")) && add(&o, t) && (!br || add(&o, ")"));
    }
    if (!ok) { free(o.s); return NULL; }
    return o.s;
}

// One number's digits as the locale writes them. "3." keeps its mark, which
// unum_localize() leaves alone.
static void number(char out[CALC_SHOW_MAX], const char *s, int n, int group) {
    if (n >= CALC_SHOW_MAX / 2) n = CALC_SHOW_MAX / 2;
    memcpy(out, s, (size_t)n);
    out[n] = '\0';
    char *dot = n && out[n - 1] == '.' ? out + n - 1 : NULL;
    if (dot) *dot = '\0';
    unum_localize(out, CALC_SHOW_MAX, group ? UNUM_GROUP : 0);
    if (dot) strlcat(out, localeconv()->decimal_point, CALC_SHOW_MAX);
}

static void value_text(double v, char out[CALC_SHOW_MAX], int group, const char *minus) {
    char t[40], num[CALC_SHOW_MAX];
    uexpr_format(v, t, sizeof t);
    int neg = t[0] == '-';
    number(num, t + neg, (int)strlen(t + neg), group);
    snprintf(out, CALC_SHOW_MAX, "%s%s", neg ? minus : "", num);
}

void calc_show_value(double v, char out[CALC_SHOW_MAX]) { value_text(v, out, 1, MINUS); }
void calc_copy_value(double v, char out[CALC_SHOW_MAX]) { value_text(v, out, 0, "-"); }

char *calc_show(const char *e, const double *ans, int group) {
    struct str o = { 0 };
    int ok = add(&o, "");
    for (int i = 0; ok && e[i]; ) {
        char t[CALC_SHOW_MAX] = { e[i], 0 };
        int n = 1, br = 0;
        if (in_num(e[i])) {
            while (in_num(e[i + n])) n++;
            number(t, e + i, n, group);
        } else if (e[i] == UEXPR_ANS && ans) {
            br = needs_bracket(e, i, *ans);
            value_text(*ans, t, group, MINUS);
        } else if (is_sign(e, i)) {
            strcpy(t, MINUS);
        } else {
            switch (e[i]) {
            case '+': strcpy(t, " + "); break;
            case '-': strcpy(t, " " MINUS " "); break;
            case '*': strcpy(t, " \xC3\x97 "); break;
            case '/': strcpy(t, " \xC3\xB7 "); break;
            case '%': strcpy(t, " %"); break;
            }
        }
        ok = (!br || add(&o, "(")) && add(&o, t) && (!br || add(&o, ")"));
        i += n;
    }
    if (!ok) { free(o.s); return NULL; }
    return o.s;
}

const char *calc_why(enum uexpr_result r) {
    switch (r) {
    case UEXPR_DIVZERO: return "Cannot divide by zero";
    case UEXPR_RANGE:   return "Too large to show";
    case UEXPR_POWER:   return "Whole powers only, up to 1024";
    default:            return "Not a sum";
    }
}

// Text from somewhere else in uexpr's language: the locale's decimal mark,
// spaces, thousands and × ÷ − · signs understood. 0 when it holds anything a
// sum does not. `out` holds at least strlen(s) + 1.
static int clean(const char *s, char *out) {
    const struct lconv *lc = localeconv();
    char dec = lc->decimal_point[0] ? lc->decimal_point[0] : '.', sep = lc->thousands_sep[0];
    static const struct { const char *from; char to; } SIGNS[] = {
        { "\xC3\x97", '*' }, { "\xC2\xB7", '*' }, { "\xC3\xB7", '/' }, { MINUS, '-' },
        { "\xC2\xA0", 0 }, { "\xE2\x80\xAF", 0 },   // the two no-break spaces a grouped number has
    };
    while (*s) {
        char ch = *s;
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') { s++; continue; }
        if (ch == dec) { *out++ = '.'; s++; continue; }
        if (sep && ch == sep) { s++; continue; }
        if (is_digit(ch) || is_op(ch) || strchr(".%()=", ch)) { *out++ = ch; s++; continue; }
        size_t k = 0, n = sizeof SIGNS / sizeof SIGNS[0], len = 0;
        for (; k < n; k++)
            if (!strncmp(s, SIGNS[k].from, len = strlen(SIGNS[k].from))) break;
        if (k == n) return 0;
        if (SIGNS[k].to) *out++ = SIGNS[k].to;
        s += len;
    }
    *out = '\0';
    return 1;
}

// Types `keys` with no `=`. A '-' after a '+' or '-' is the sign the text
// means, which the key alone would take for a second try at the operator.
static void type(struct calc *c, const char *keys, int n) {
    for (int i = 0; i < n; i++)
        calc_input(c, i && keys[i] == '-' && (keys[i - 1] == '-' || keys[i - 1] == '+') ? 's' : keys[i]);
}

int calc_paste(struct calc *c, const char *text) {
    char *keys = malloc(strlen(text) + 1);
    struct calc try = { 0 };
    int ok = 0, end = 0;
    if (keys && calc_init(&try) && clean(text, keys)) {
        int n = (int)strlen(keys);
        if (n && keys[n - 1] == '=') { n--; end = 1; }
        keys[n] = '\0';
        // TYPED ON ITS OWN FIRST: only if that is the same sum as the text --
        // no digit past what a number holds, no second point dropped.
        double a = 0, b = 0;
        type(&try, keys, n);
        enum uexpr_result want = uexpr_calc(keys, NULL, &a);
        ok = want != UEXPR_SYNTAX && uexpr_calc(try.expr, NULL, &b) == want && a == b;
        if (ok && c->done) clear(c);
        if (ok) type(c, keys, n);
    }
    calc_free(&try);
    free(keys);
    return !ok ? 0 : end ? 2 : 1;
}
