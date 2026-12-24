// The sum being typed; see calc_engine.h.
#include "apps/apps/calculator/calc_engine.h"
#include "base/ugrow.h"
#include "base/unum.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NUM_DIGITS 15   // a double holds these exactly; uexpr takes 17
#define EXP_DIGITS 3

#define MINUS "\xE2\x88\x92"   // U+2212, as wide as the plus

// The words of uexpr's language: the key that types one, and how it is shown.
// A function is typed and taken back with its bracket.
static const struct word { int key; const char *word, *shown; } WORDS[] = {
    { CALC_SQRT, "sqrt", "\xE2\x88\x9A" }, { CALC_CBRT, "cbrt", "\xE2\x88\x9B" }, { CALC_ABS, "abs", "abs" },
    { CALC_LN, "ln", "ln" }, { CALC_LOG, "log", "log" },
    { CALC_SIN, "sin", "sin" }, { CALC_COS, "cos", "cos" }, { CALC_TAN, "tan", "tan" },
    { CALC_ASIN, "asin", "sin\xE2\x81\xBB\xC2\xB9" }, { CALC_ACOS, "acos", "cos\xE2\x81\xBB\xC2\xB9" },
    { CALC_ATAN, "atan", "tan\xE2\x81\xBB\xC2\xB9" },
    { CALC_PI, "pi", "\xCF\x80" }, { CALC_E, "e", "e" },
};
#define WORD_COUNT ((int)(sizeof WORDS / sizeof WORDS[0]))

static int is_func(const struct word *w) { return w->key != CALC_PI && w->key != CALC_E; }

static int is_op(char c)     { return c == '+' || c == '-' || c == '*' || c == '/' || c == '^'; }
static int is_digit(char c)  { return c >= '0' && c <= '9'; }
static int is_letter(char c) { return c >= 'a' && c <= 'z'; }
static int in_num(char c)    { return is_digit(c) || c == '.' || c == 'E'; }
// Ends an operand: what may be followed by an operator. A letter is a
// constant's; a function's is followed by its bracket.
static int ends(char c) {
    return is_digit(c) || c == '.' || c == ')' || c == '%' || c == '!' || c == UEXPR_ANS || is_letter(c);
}

// The word at `s`, or NULL.
static const struct word *word_at(const char *s) {
    size_t n = strspn(s, "abcdefghijklmnopqrstuvwxyz");
    for (int i = 0; i < WORD_COUNT; i++)
        if (strlen(WORDS[i].word) == n && !memcmp(s, WORDS[i].word, n)) return &WORDS[i];
    return NULL;
}

// Is the '-' at `i` a sign, not a subtraction? (An exponent's is neither.)
static int is_sign(const char *e, int i) {
    return e[i] == '-' && (i == 0 || is_op(e[i - 1]) || e[i - 1] == '(');
}

// Part of a number: the '-' of 1E-5 too.
static int num_at(const char *e, int i) { return in_num(e[i]) || (e[i] == '-' && i > 0 && e[i - 1] == 'E'); }

static char last(const struct calc *c) { return c->len ? c->expr[c->len - 1] : 0; }

static int room(struct calc *c, int more) { return UGROW(c->expr, c->cap, c->len + more + 1); }

static void put(struct calc *c, char ch) {
    if (!room(c, 1)) return;
    c->expr[c->len++] = ch;
    c->expr[c->len] = '\0';
}

static void put_all(struct calc *c, const char *s) {
    if (!room(c, (int)strlen(s))) return;
    while (*s) put(c, *s++);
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

// Where the number that ends at `end` starts, `end` when none does.
static int num_start(const struct calc *c, int end) {
    while (end > 0 && num_at(c->expr, end - 1)) end--;
    return end;
}

// An exponent nobody finished: 5E or 5E- is 5 to every key that is not its.
static void drop_exponent(struct calc *c) {
    int n = c->len;
    if (n > 1 && c->expr[n - 1] == '-' && c->expr[n - 2] == 'E') n--;
    if (n && c->expr[n - 1] == 'E') cut(c, n - 1);
}

// Room for a digit: after an answer a new sum, after an operand that is not
// itself a number a times.
static void open_number(struct calc *c) {
    if (c->done) clear(c);
    char l = last(c);
    if (ends(l) && !in_num(l)) put(c, '*');
}

// Room for anything else that starts an operand.
static void open_operand(struct calc *c) {
    open_number(c);
    drop_exponent(c);
    if (in_num(last(c))) put(c, '*');
}

static void digit(struct calc *c, char d) {
    open_number(c);
    int at = num_start(c, c->len), digits = 0, max = NUM_DIGITS;
    for (int i = at; i < c->len; i++) {
        if (c->expr[i] == 'E') { digits = 0; max = EXP_DIGITS; }
        digits += is_digit(c->expr[i]);
    }
    if (digits >= max) return;
    if (c->len - at == 1 && c->expr[at] == '0') cut(c, at);   // 05 is 5
    put(c, d);
}

static void point(struct calc *c) {
    open_number(c);
    int at = num_start(c, c->len);
    for (int i = at; i < c->len; i++)
        if (c->expr[i] == '.' || c->expr[i] == 'E') return;
    if (at == c->len) put(c, '0');
    put(c, '.');
}

static void exponent(struct calc *c) {
    open_number(c);
    int at = num_start(c, c->len);
    for (int i = at; i < c->len; i++)
        if (c->expr[i] == 'E') return;
    if (at == c->len) put(c, '1');
    put(c, 'E');
}

#define ROOT "^(+1/"   // what ʸ√x types

static int ends_with(const struct calc *c, const char *s) {
    int n = (int)strlen(s);
    return c->len > n && !strcmp(c->expr + c->len - n, s);
}

static void close_power(struct calc *c);
static int close_root(struct calc *c);
static int power_start(const struct calc *c);
static void bracket(struct calc *c, int at);

static void op(struct calc *c, char o) {
    if (!carry_on(c)) return;
    if (o == '-' && last(c) == 'E') { put(c, '-'); return; }
    drop_exponent(c);
    if (o == '-' && (!c->len || last(c) == '(' || (is_op(last(c)) && last(c) != '-' && last(c) != '+'))) {
        put(c, '-');   // a sign: at the start, in a bracket, after × ÷ ^
        return;
    }
    if (o == '-' && is_sign(c->expr, c->len - 1)) return;   // one is enough
    if (ends_with(c, ROOT)) return;   // no degree yet
    int n = c->len;
    while (n > 0 && is_op(c->expr[n - 1])) n--;
    if (n > 0 && c->expr[n - 1] == '(') return;   // nothing in the bracket yet to join
    cut(c, n);
    if (!n) put(c, '0');
    int root = close_root(c);
    if (o == '^' && root) bracket(c, power_start(c));
    else if (o == '^') close_power(c);
    put(c, o);
}

// Where the operand that ends at `i` starts: a number, a constant, the answer,
// a bracket with its function, each with its percents and factorials.
static int operand_start(const struct calc *c, int i) {
    const char *e = c->expr;
    while (i > 0 && (e[i - 1] == '%' || e[i - 1] == '!')) i--;
    if (i > 0 && e[i - 1] == ')') {
        int depth = 0;
        do {
            i--;
            depth += e[i] == ')' ? 1 : e[i] == '(' ? -1 : 0;
        } while (i > 0 && depth);
    } else if (i > 0 && e[i - 1] == UEXPR_ANS) {
        return i - 1;
    } else if (i > 0 && !is_letter(e[i - 1])) {
        return num_start(c, i);
    }
    while (i > 0 && is_letter(e[i - 1])) i--;
    return i;
}

// The same with the powers it is the exponent of: of 5*2^-3, 2's start.
static int power_start(const struct calc *c) {
    const char *e = c->expr;
    int at = operand_start(c, c->len);
    for (;;) {
        int hat = at > 1 && e[at - 1] == '-' ? at - 2 : at - 1;
        if (hat < 1 || e[hat] != '^') return at;
        at = operand_start(c, hat);
    }
}

static void insert(struct calc *c, int at, char ch) {
    if (!room(c, 1)) return;
    memmove(c->expr + at + 1, c->expr + at, (size_t)(c->len - at + 1));
    c->expr[at] = ch;
    c->len++;
}

static void take_out(struct calc *c, int at) {
    memmove(c->expr + at, c->expr + at + 1, (size_t)(c->len - at));
    c->len--;
}

static void turn_sign(struct calc *c) {
    if (!carry_on(c)) return;
    if (c->len == 1 && last(c) == UEXPR_ANS) {
        c->ans = c->ans == 0 ? 0 : -c->ans;
        return;
    }
    if (c->len && is_sign(c->expr, c->len - 1)) { cut(c, c->len - 1); return; }
    for (int i = num_start(c, c->len); i < c->len; i++) {   // the exponent, once it is being typed
        if (c->expr[i] != 'E') continue;
        if (c->expr[i + 1] == '-') take_out(c, i + 1);
        else insert(c, i + 1, '-');
        return;
    }
    // 3² turned is -3², but 2^3 is 2^-3: that exponent was typed as a number.
    int at = last(c) == ')' ? power_start(c) : ends(last(c)) ? operand_start(c, c->len) : c->len;
    if (at > 0 && is_sign(c->expr, at - 1)) take_out(c, at - 1);
    else insert(c, at, '-');
}

// What x², x³ and 1/x type, and Backspace takes back whole.
static const char *const POWERS[] = { "^(+2)", "^(+3)", "^(+-1)" };

// The length of the one the sum ends in, or 0.
static int ends_in_power(const struct calc *c) {
    for (int i = 0; i < 3; i++)
        if (ends_with(c, POWERS[i])) return (int)strlen(POWERS[i]);
    return 0;
}

static void bracket(struct calc *c, int at) {
    insert(c, at, '(');
    put(c, ')');
}

// The root whose degree the sum ends in, closed: 27 ʸ√x 3 + 1 is 4. 0 for none.
static int close_root(struct calc *c) {
    int n = (int)strlen(ROOT), at = operand_start(c, c->len);
    if (at > 0 && is_sign(c->expr, at - 1)) at--;
    if (at < n || at == c->len || memcmp(c->expr + at - n, ROOT, (size_t)n)) return 0;
    put(c, ')');
    return 1;
}

// Before a key that binds tighter than ^ or as tight: x² then n! is (x²)!,
// where 3^(2)! would be 3^(2!).
static void close_power(struct calc *c) {
    if (ends_in_power(c)) bracket(c, power_start(c));
}

// "^(+2)" onto what was last typed, in a bracket if that is a power already:
// 3³ cubed is (3³)³, where 3^3^3 would be 3^27.
static void raise(struct calc *c, const char *power) {
    if (!carry_on(c)) return;
    drop_exponent(c);
    if (!ends(last(c))) return;
    int at = power_start(c);
    if (at != operand_start(c, c->len)) bracket(c, at);
    put_all(c, power);
}

static void postfix(struct calc *c, char ch) {
    if (!carry_on(c)) return;
    drop_exponent(c);
    if (!ends(last(c)) || (ch == '%' && last(c) == '%')) return;
    close_power(c);
    put(c, ch);
}

static void word(struct calc *c, const struct word *w) {
    open_operand(c);
    put_all(c, w->word);
    if (is_func(w)) put(c, '(');
}

void calc_number(struct calc *c, double v) {
    char t[CALC_SHOW_MAX];
    uexpr_format(v, t, sizeof t);
    open_operand(c);
    if (v < 0) put(c, '(');   // -3 to a power
    put_all(c, t);
    if (v < 0) put(c, ')');
}

int calc_lone_number(const struct calc *c, double *out) {
    *out = c->value;
    if (c->done) return c->result == UEXPR_OK;
    const char *s = c->expr + (c->expr[0] == '-');
    if (s[0] == UEXPR_ANS ? s[1] != 0 : s[strspn(s, "0123456789.E")] != 0) return 0;
    return uexpr_calc(c->expr, &c->ans, c->angle, out) == UEXPR_OK;
}

static void answer(struct calc *c) {
    if (!c->have_last) return;
    if (c->done && c->result == UEXPR_OK) { carry_on(c); return; }
    open_operand(c);
    // One UEXPR_ANS a sum, and ± may have turned the one it has.
    if (strchr(c->expr, UEXPR_ANS) && c->ans != c->last) {
        if (c->ans != -c->last) { calc_number(c, c->last); return; }
        // The same one turned: both exactly, the minus on the one below 0.
        int below = c->ans > 0;
        if (below) put(c, UEXPR_ANS);
        for (int i = below ? c->len - 1 : 0; i < c->len; i++) {
            if (c->expr[i] != UEXPR_ANS) continue;
            insert(c, i + 1, ')');
            insert(c, i, '-');
            insert(c, i, '(');
            i += 3;
        }
        if (below) return;
    }
    c->ans = c->last;
    put(c, UEXPR_ANS);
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
    if (ends_in_power(c)) { cut(c, c->len - ends_in_power(c)); return; }
    if (!c->len) return;
    int n = c->len - 1;
    if (c->expr[n] == '(' || is_letter(c->expr[n]))
        while (n > 0 && is_letter(c->expr[n - 1])) n--;
    if (n > 1 && c->expr[n - 1] == '+' && c->expr[n - 2] == '(') n--;   // a key's mark, which nobody sees
    cut(c, n);
}

static int equals(struct calc *c) {
    if (c->done) return 0;
    drop_exponent(c);
    int n = c->len;
    while (n > 0 && (is_op(c->expr[n - 1]) || c->expr[n - 1] == '('))
        if (c->expr[--n] == '(')
            while (n > 0 && is_letter(c->expr[n - 1])) n--;
    cut(c, n);
    if (!n) return 0;
    for (int d = depth_of(c); d > 0; d--) put(c, ')');
    c->result = uexpr_calc(c->expr, &c->ans, c->angle, &c->value);
    c->done = 1;
    if (c->result != UEXPR_OK) return 0;
    c->last = c->value;
    c->have_last = 1;
    for (int i = 0; i < c->len; i++) {
        char ch = c->expr[i];
        if (ch == '%' || ch == '!' || (ch == '(' && i && is_letter(c->expr[i - 1])) ||
            (is_op(ch) && !is_sign(c->expr, i) && !num_at(c->expr, i))) return 1;
    }
    return 0;
}

int calc_input(struct calc *c, int key) {
    if (key > 0 && key < 0x80 && is_digit((char)key)) { digit(c, (char)key); return 0; }
    if (key > 0 && key < 0x80 && is_op((char)key)) { op(c, (char)key); return 0; }
    for (int i = 0; i < WORD_COUNT; i++)
        if (WORDS[i].key == key) { word(c, &WORDS[i]); return 0; }
    switch (key) {
    case '.': point(c); break;
    case 'E': exponent(c); break;
    case '%': case '!': postfix(c, (char)key); break;
    case '(':
        open_operand(c);
        put(c, '(');
        break;
    case ')':
        if (c->done) break;
        drop_exponent(c);
        if (depth_of(c) > 0 && ends(last(c))) put(c, ')');
        break;
    case CALC_SQUARE:  raise(c, POWERS[0]); break;
    case CALC_CUBE:    raise(c, POWERS[1]); break;
    case CALC_INVERSE: raise(c, POWERS[2]); break;
    case CALC_EXP: open_operand(c); put_all(c, "e^("); break;
    case CALC_TEN: open_operand(c); put_all(c, "10^("); break;
    case CALC_ROOT:
        op(c, '^');
        if (last(c) == '^') put_all(c, ROOT + 1);
        break;
    case UEXPR_ANS: answer(c); break;
    case 's': turn_sign(c); break;
    case 'B': back(c); break;
    case 'C': clear(c); break;
    case '=': return equals(c);
    }
    return 0;
}

int calc_uses_angle(const char *e) { return strstr(e, "sin") || strstr(e, "cos") || strstr(e, "tan"); }

void calc_set_angle(struct calc *c, enum uexpr_angle angle) {
    // A remembered sum's text has its answers rounded: not again for nothing.
    if (angle == c->angle) return;
    c->angle = angle;
    if (!c->done || !calc_uses_angle(c->expr)) return;
    c->result = uexpr_calc(c->expr, &c->ans, angle, &c->value);
    if (c->result == UEXPR_OK) c->last = c->value;
    c->have_last |= c->result == UEXPR_OK;
}

int calc_recall(struct calc *c, const char *expr, double value) {
    if (!set(c, expr)) return 0;
    c->done = 1;
    c->result = UEXPR_OK;
    c->value = c->last = value;
    c->have_last = 1;
    return 1;
}

// --- as text --------------------------------------------------------------------

// -3 to a power needs its bracket: -3^2 is -9. A factorial the same.
static int needs_bracket(const char *e, int i, double ans) {
    return ans < 0 && (e[i + 1] == '^' || e[i + 1] == '!');
}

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
// unum_localize() leaves alone, and 1.5E-3 its exponent.
static void number(char out[CALC_SHOW_MAX], const char *s, int n, int group) {
    if (n >= CALC_SHOW_MAX / 2) n = CALC_SHOW_MAX / 2;
    const char *exp = memchr(s, 'E', (size_t)n);
    int m = exp ? (int)(exp - s) : n;
    memcpy(out, s, (size_t)m);
    out[m] = '\0';
    char *dot = m && out[m - 1] == '.' ? out + m - 1 : NULL;
    if (dot) *dot = '\0';
    unum_localize(out, CALC_SHOW_MAX, group ? UNUM_GROUP : 0);
    if (dot) strlcat(out, localeconv()->decimal_point, CALC_SHOW_MAX);
    for (int i = m; i < n; i++)
        strlcat(out, s[i] == '-' ? MINUS : (char[2]){ s[i], 0 }, CALC_SHOW_MAX);
}

// 0-9, small and high.
static const char *const HIGH[] = {
    "\xE2\x81\xB0", "\xC2\xB9", "\xC2\xB2", "\xC2\xB3", "\xE2\x81\xB4",
    "\xE2\x81\xB5", "\xE2\x81\xB6", "\xE2\x81\xB7", "\xE2\x81\xB8", "\xE2\x81\xB9",
};
#define HIGH_MINUS "\xE2\x81\xBB"
#define HIGH_MAX   5   // longer powers stay as they were typed

static void add_high(char out[CALC_SHOW_MAX], const char *s, int n) {
    for (int i = 0; i < n; i++) strlcat(out, s[i] == '-' ? HIGH_MINUS : HIGH[s[i] - '0'], CALC_SHOW_MAX);
}

static void value_text(double v, char out[CALC_SHOW_MAX], int group, const char *minus) {
    char t[40], num[CALC_SHOW_MAX];
    uexpr_format(v, t, sizeof t);
    int neg = t[0] == '-';
    number(num, t + neg, (int)strlen(t + neg), group);
    snprintf(out, CALC_SHOW_MAX, "%s%s", neg ? minus : "", num);
}

// The one place an exponent is written out: in a sum, 2 ÷ 1.5 × 10³ would
// read as another sum.
void calc_show_value(double v, char out[CALC_SHOW_MAX]) {
    char t[40];
    uexpr_format(v, t, sizeof t);
    char *e = strchr(t, 'E');
    if (!e) { value_text(v, out, 1, MINUS); return; }
    int neg = t[0] == '-';
    char num[CALC_SHOW_MAX];
    number(num, t + neg, (int)(e - t) - neg, 1);
    snprintf(out, CALC_SHOW_MAX, "%s%s \xC3\x97 10", neg ? MINUS : "", num);
    add_high(out, e + 1, (int)strlen(e + 1));
}

void calc_copy_value(double v, char out[CALC_SHOW_MAX]) {
    char t[40];
    uexpr_format(v, t, sizeof t);
    char *e = strchr(t, 'E');
    if (!e) { value_text(v, out, 0, "-"); return; }
    int neg = t[0] == '-';
    char num[CALC_SHOW_MAX];
    number(num, t + neg, (int)(e - t) - neg, 0);
    snprintf(out, CALC_SHOW_MAX, "%s%s%s", neg ? "-" : "", num, e);   // a plain '-', for a spreadsheet
}

// "^(2)" or "^(+2)" at `s`: its length, with the digits' place and count; 0 for a power
// that is not a short whole number, or has something binding tighter after it.
static int high_power(const char *s, const char **at, int *n) {
    if (s[0] != '^' || s[1] != '(') return 0;
    const char *p = s + 2 + (s[2] == '+');
    int neg = *p == '-', k = neg;
    while (is_digit(p[k])) k++;
    if (k == neg || k > HIGH_MAX || p[k] != ')' || (p[k + 1] && strchr("^!%", p[k + 1]))) return 0;
    *at = p;
    *n = k;
    return (int)(p - s) + k + 1;
}

char *calc_show(const char *e, const double *ans, int group) {
    struct str o = { 0 };
    int ok = add(&o, "");
    for (int i = 0; ok && e[i]; ) {
        char t[CALC_SHOW_MAX] = { e[i], 0 };
        int n = 1, br = 0, digits;
        const char *at;
        const struct word *w = is_letter(e[i]) ? word_at(e + i) : NULL;
        if (w) {
            n = (int)strlen(w->word);
            strlcpy(t, w->shown, sizeof t);
        } else if (e[i] == '^' && high_power(e + i, &at, &digits)) {
            n = high_power(e + i, &at, &digits);
            t[0] = '\0';
            add_high(t, at, digits);
        } else if (in_num(e[i])) {
            while (e[i + n] && num_at(e, i + n)) n++;
            number(t, e + i, n, group);
        } else if (e[i] == UEXPR_ANS && ans) {
            br = needs_bracket(e, i, *ans);
            value_text(*ans, t, group, MINUS);
        } else if (is_sign(e, i)) {
            strlcpy(t, MINUS, sizeof t);
        } else {
            switch (e[i]) {
            case '+': strlcpy(t, i && e[i - 1] == '(' ? "" : " + ", sizeof t); break;   // a key's mark (calc_engine.h)
            case '-': strlcpy(t, " " MINUS " ", sizeof t); break;
            case '*': strlcpy(t, " \xC3\x97 ", sizeof t); break;
            case '/': strlcpy(t, " \xC3\xB7 ", sizeof t); break;
            case '%': strlcpy(t, " %", sizeof t); break;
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
    case UEXPR_DOMAIN:  return "Not defined";
    default:            return "Not a sum";
    }
}

// The digit or minus written small and high at `s`, and its length; 0 for none.
static char high_at(const char *s, int *n) {
    *n = 3;
    if (!strncmp(s, HIGH_MINUS, 3)) return '-';
    for (int i = 0; i < 10; i++)
        if (!strncmp(s, HIGH[i], (size_t)(*n = (int)strlen(HIGH[i])))) return (char)('0' + i);
    return 0;
}

// Text from somewhere else in uexpr's language: the locale's decimal mark,
// spaces, thousands, × ÷ − · signs, small high powers and 1.5e-3 understood.
// 0 when it holds anything a sum does not, an unknown word too. `out` holds
// CLEAN_ROOM(strlen(s)).
#define CLEAN_ROOM(n) (3 * (n) + 1)   // the most a byte becomes: '²', two bytes, is "^(+2)"
static int clean(const char *s, char *out) {
    const struct lconv *lc = localeconv();
    char dec = lc->decimal_point[0] ? lc->decimal_point[0] : '.', sep = lc->thousands_sep[0];
    static const struct { const char *from, *to; } SIGNS[] = {
        { "\xC3\x97", "*" }, { "\xC2\xB7", "*" }, { "\xC3\xB7", "/" }, { MINUS, "-" },
        { "\xC2\xA0", "" }, { "\xE2\x80\xAF", "" },   // the two no-break spaces a grouped number has
    };
    const char *start = out, *end = out + CLEAN_ROOM(strlen(s));
    while (*s) {
        char ch = *s, prev = out > start ? out[-1] : 0;
        int n;
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') { s++; continue; }
        if (ch == dec) { *out++ = '.'; s++; continue; }
        if (sep && ch == sep) { s++; continue; }
        if ((ch == 'e' || ch == 'E') && (is_digit(prev) || prev == '.')) {
            int sign = s[1] == '-' || s[1] == '+', minus = !strncmp(s + 1, MINUS, 3);
            if (is_digit(s[1 + (minus ? 3 : sign)])) {
                *out++ = 'E';
                if (minus || s[1] == '-') *out++ = '-';
                s += 1 + (minus ? 3 : sign);
                continue;
            }
        }
        int k = 0;   // as shown: √ π sin⁻¹, the longest that fits (sin is a word itself)
        for (int i = 1, best = 0; i <= WORD_COUNT; i++) {
            n = (int)strlen(WORDS[i - 1].shown);
            if (n > best && !strncmp(s, WORDS[i - 1].shown, (size_t)n)) { best = n; k = i; }
        }
        if (k && !is_letter(WORDS[k - 1].shown[strlen(WORDS[k - 1].shown) - 1])) {
            out += strlcpy(out, WORDS[k - 1].word, (size_t)(end - out));
            s += strlen(WORDS[k - 1].shown);
            continue;
        }
        if (is_letter(ch)) {
            const struct word *w = word_at(s);
            if (!w) return 0;
            out += strlcpy(out, w->word, (size_t)(end - out));
            s += strlen(w->word);
            continue;
        }
        if (is_digit(ch) || is_op(ch) || strchr(".%()=!", ch)) { *out++ = ch; s++; continue; }
        if (high_at(s, &n)) {
            *out++ = '^';
            *out++ = '(';
            *out++ = '+';
            for (char d; (d = high_at(s, &n)); s += n) *out++ = d;
            *out++ = ')';
            continue;
        }
        size_t j = 0, len = 0;
        for (; j < sizeof SIGNS / sizeof SIGNS[0]; j++)
            if (!strncmp(s, SIGNS[j].from, len = strlen(SIGNS[j].from))) break;
        if (j == sizeof SIGNS / sizeof SIGNS[0]) return 0;
        if (SIGNS[j].to[0]) *out++ = SIGNS[j].to[0];
        s += len;
    }
    *out = '\0';
    return 1;
}

// Types `keys` with no `=`. A '-' after a '+' or '-' is the sign the text
// means, which the key alone would take for a second try at the operator.
static void type(struct calc *c, const char *keys, int n) {
    for (int i = 0; i < n; i++) {
        if (keys[i] == '^' && ends(last(c)) && !strncmp(keys + i, "^(+", 3)) {   // a small high power
            put_all(c, "^(+");
            i += 2;
            if (keys[i + 1] == '-') { put(c, '-'); i++; }
            continue;
        }
        const struct word *w = is_letter(keys[i]) ? word_at(keys + i) : NULL;
        if (w) {
            calc_input(c, w->key);
            i += (int)strlen(w->word) - 1 + is_func(w);   // its bracket came with it
            continue;
        }
        calc_input(c, i && keys[i] == '-' && (keys[i - 1] == '-' || keys[i - 1] == '+') ? 's' : keys[i]);
    }
}

int calc_paste(struct calc *c, const char *text) {
    char *keys = malloc(CLEAN_ROOM(strlen(text)));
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
        enum uexpr_result want = uexpr_calc(keys, NULL, c->angle, &a);
        ok = want != UEXPR_SYNTAX && uexpr_calc(try.expr, NULL, c->angle, &b) == want && a == b;
        if (ok && c->done) clear(c);
        if (ok) type(c, keys, n);
    }
    calc_free(&try);
    free(keys);
    return !ok ? 0 : end ? 2 : 1;
}
