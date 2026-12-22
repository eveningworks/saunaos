// Programmer mode's sum; see calc_prog.h.
#include "apps/apps/calculator/calc_prog.h"
#include "base/ugrow.h"
#include "base/unum.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define DEPTH_MAX 64   // brackets inside brackets: level() recurses for each

#define MINUS "\xE2\x88\x92"   // U+2212, as wide as the plus

// What joins two numbers, the tightest last. `plain` is C's, but for the two
// C has none for.
static const struct binary { int key, level; const char *shown, *plain; } BINARY[] = {
    { PROG_OR,  0, " OR ",  "|" },  { PROG_XOR, 1, " XOR ", "^" },  { PROG_AND, 2, " AND ", "&" },
    { PROG_LSH, 3, " << ",  "<<" }, { PROG_RSH, 3, " >> ",  ">>" },
    { PROG_ROL, 3, " RoL ", " rol " }, { PROG_ROR, 3, " RoR ", " ror " },
    { '+', 4, " + ", "+" }, { '-', 4, " " MINUS " ", "-" },
    { '*', 5, " \xC3\x97 ", "*" }, { '/', 5, " \xC3\xB7 ", "/" }, { PROG_MOD, 5, " mod ", "%" },
};
#define BINARIES ((int)(sizeof BINARY / sizeof BINARY[0]))
#define LEVELS 6

static const struct binary *binary_of(int kind) {
    for (int i = 0; i < BINARIES; i++)
        if (BINARY[i].key == kind) return &BINARY[i];
    return NULL;
}

static int is_prefix(int kind) { return kind == PROG_NOT || kind == PROG_NEG; }
static int opens(int kind)     { return kind == '(' || kind == PROG_SWAP; }

static int last(const struct calc_prog *p) { return p->len ? p->tok[p->len - 1].kind : 0; }
// After an operand: what may be followed by an operator.
static int ends(const struct calc_prog *p) { return last(p) == PROG_NUM || last(p) == ')'; }

static uint64_t view(const struct calc_prog *p, uint64_t v) { return uword_view(v, p->mode.type); }
static int signed_decimal(const struct calc_prog *p) { return p->mode.base == 10 && !p->mode.type.is_unsigned; }

static int put_at(struct calc_prog *p, int at, struct prog_token t) {
    if (!UGROW(p->tok, p->cap, p->len + 1)) return 0;
    memmove(p->tok + at + 1, p->tok + at, (size_t)(p->len - at) * sizeof *p->tok);
    p->tok[at] = t;
    p->len++;
    return 1;
}

static int put(struct calc_prog *p, int kind) { return put_at(p, p->len, (struct prog_token){ .kind = kind }); }

static void number(struct calc_prog *p, uint64_t v, int whole) {
    put_at(p, p->len, (struct prog_token){ PROG_NUM, whole, view(p, v) });
}

static void take_out(struct calc_prog *p, int at) {
    p->len--;
    memmove(p->tok + at, p->tok + at + 1, (size_t)(p->len - at) * sizeof *p->tok);
}

static int depth_of(const struct calc_prog *p) {
    int d = 0;
    for (int i = 0; i < p->len; i++) d += opens(p->tok[i].kind) ? 1 : p->tok[i].kind == ')' ? -1 : 0;
    return d;
}

// The most brackets any part of it is inside, closed ones too.
static int nesting(const struct calc_prog *p) {
    int d = 0, most = 0;
    for (int i = 0; i < p->len; i++) {
        d += opens(p->tok[i].kind) ? 1 : p->tok[i].kind == ')' ? -1 : 0;
        if (d > most) most = d;
    }
    return most;
}

void calc_prog_init(struct calc_prog *p) {
    memset(p, 0, sizeof *p);
    p->mode = (struct prog_mode){ 16, { 64, 0 } };
}

void calc_prog_free(struct calc_prog *p) {
    free(p->tok);
    p->tok = NULL;
    p->len = p->cap = 0;
}

static void clear(struct calc_prog *p) {
    p->len = p->done = 0;
    p->result = UEXPR_OK;
}

// --- worked out -----------------------------------------------------------------

struct eval { const struct calc_prog *p; int at; enum uexpr_result bad; };

static uint64_t fail(struct eval *e, enum uexpr_result why) {
    if (!e->bad) e->bad = why;
    return 0;
}

static int peek(const struct eval *e) { return e->at < e->p->len ? e->p->tok[e->at].kind : 0; }

static uint64_t swap_bytes(uint64_t v, int bits) { return __builtin_bswap64(v) >> (64 - bits); }

// Both are views, and so is what the caller makes of the answer.
static uint64_t join(struct eval *e, int op, uint64_t a, uint64_t b) {
    struct uword_type t = e->p->mode.type;
    int64_t sa = (int64_t)a, sb = (int64_t)b;
    uint64_t low = a & uword_mask(t.bits);
    int turn = (int)(b & (uint64_t)(t.bits - 1)), neg = !t.is_unsigned && sb < 0;
    switch (op) {
    case '+': return a + b;
    case '-': return a - b;
    case '*': return a * b;
    case PROG_AND: return a & b;
    case PROG_OR:  return a | b;
    case PROG_XOR: return a ^ b;
    case '/':
    case PROG_MOD:
        if (!b) return fail(e, UEXPR_DIVZERO);
        if (t.is_unsigned) return op == '/' ? a / b : a % b;
        if (sb == -1) return op == '/' ? 0 - a : 0;   // the least number's would trap
        return (uint64_t)(op == '/' ? sa / sb : sa % sb);
    case PROG_LSH:
        if (neg) return fail(e, UEXPR_DOMAIN);
        return b >= (uint64_t)t.bits ? 0 : a << b;
    case PROG_RSH:
        if (neg) return fail(e, UEXPR_DOMAIN);
        if (b >= (uint64_t)t.bits) return !t.is_unsigned && sa < 0 ? ~0ull : 0;
        return t.is_unsigned ? a >> b : (uint64_t)(sa >> b);
    case PROG_ROR: turn = (t.bits - turn) & (t.bits - 1);   // fall through
    case PROG_ROL: return turn ? low << turn | low >> (t.bits - turn) : a;
    }
    return fail(e, UEXPR_SYNTAX);
}

static uint64_t level(struct eval *e, int n);

static uint64_t operand(struct eval *e) {
    int from = e->at;
    while (is_prefix(peek(e))) e->at++;
    int to = e->at, kind = peek(e);
    uint64_t v = 0;
    if (kind == PROG_NUM) {
        v = view(e->p, e->p->tok[e->at++].v);
    } else if (opens(kind)) {
        e->at++;
        v = level(e, 0);
        if (peek(e) != ')') return fail(e, UEXPR_SYNTAX);
        e->at++;
        if (kind == PROG_SWAP) v = view(e->p, swap_bytes(v, e->p->mode.type.bits));
    } else {
        return fail(e, UEXPR_SYNTAX);
    }
    while (to > from) v = view(e->p, e->p->tok[--to].kind == PROG_NOT ? ~v : 0 - v);
    return v;
}

static uint64_t level(struct eval *e, int n) {
    if (n == LEVELS) return operand(e);
    uint64_t v = level(e, n + 1);
    for (;;) {
        const struct binary *b = binary_of(peek(e));
        if (e->bad || !b || b->level != n) return v;
        e->at++;
        uint64_t r = level(e, n + 1);
        if (e->bad) return 0;
        v = view(e->p, join(e, b->key, v, r));
    }
}

static enum uexpr_result work_out(const struct calc_prog *p, uint64_t *out) {
    struct eval e = { .p = p };
    uint64_t v = level(&e, 0);
    if (!e.bad && e.at < p->len) return UEXPR_SYNTAX;
    if (!e.bad) *out = v;
    return e.bad;
}

static void answer_it(struct calc_prog *p) {
    p->done = 1;
    p->result = work_out(p, &p->value);
    if (p->result != UEXPR_OK) return;
    p->last = p->value;
    p->have_last = 1;
}

// --- keys -----------------------------------------------------------------------

// The answer becomes the start of a new sum. 0 when there is none (an error).
static int carry_on(struct calc_prog *p) {
    if (!p->done) return 1;
    if (p->result != UEXPR_OK) return 0;
    uint64_t v = p->value;
    clear(p);
    number(p, v, 1);
    return 1;
}

// Room for what starts an operand: after an answer a new sum, after an
// operand a times.
static void open_operand(struct calc_prog *p) {
    if (p->done) clear(p);
    if (ends(p)) put(p, '*');
}

static void digit(struct calc_prog *p, unsigned d) {
    unsigned base = (unsigned)p->mode.base;
    if (d >= base) return;
    if (p->done) clear(p);
    if (last(p) != PROG_NUM || p->tok[p->len - 1].whole) {
        open_operand(p);
        number(p, 0, 0);
        if (last(p) != PROG_NUM) return;   // out of memory
    }
    struct prog_token *t = &p->tok[p->len - 1];
    uint64_t v = view(p, t->v), most = uword_mask(p->mode.type.bits);
    int neg = 0;
    if (signed_decimal(p)) {
        // The sign belongs to the number, so that the least one can be typed.
        if (!v && d && p->len > 1 && t[-1].kind == PROG_NEG) {
            take_out(p, p->len - 2);
            t = &p->tok[p->len - 1];
            neg = 1;
        }
        neg |= v >> 63;
        if (neg) v = 0 - v;
        most = (most >> 1) + (uint64_t)neg;
    } else {
        v &= most;
    }
    if (v > (most - d) / base) return;
    v = v * base + d;
    t->v = view(p, neg ? 0 - v : v);
}

static void op(struct calc_prog *p, int kind) {
    if (!carry_on(p)) return;
    int l = last(p);
    if (kind == '-' && !ends(p) && l != '+' && l != '-') {   // a sign: at the start, in a bracket, after × AND ...
        if (l != PROG_NEG) put(p, PROG_NEG);
        return;
    }
    int n = p->len;
    while (n > 0 && (is_prefix(p->tok[n - 1].kind) || binary_of(p->tok[n - 1].kind))) n--;
    if (n > 0 && opens(p->tok[n - 1].kind)) return;   // nothing in the bracket yet to join
    p->len = n;
    if (!n) number(p, 0, 0);
    put(p, kind);
}

// Where the operand the sum ends in starts, with the signs and NOTs before it.
static int operand_start(const struct calc_prog *p) {
    int i = p->len, depth = 0;
    do {
        i--;
        depth += p->tok[i].kind == ')' ? 1 : opens(p->tok[i].kind) ? -1 : 0;
    } while (i > 0 && depth);
    while (i > 0 && is_prefix(p->tok[i - 1].kind)) i--;
    return i;
}

// NOT and the sign, onto what was last typed or before what comes: twice is
// not at all.
static void prefix(struct calc_prog *p, int kind) {
    if (!carry_on(p)) return;
    int at = ends(p) ? operand_start(p) : p->len;
    if (ends(p) && p->tok[at].kind == kind) take_out(p, at);
    else if (!ends(p) && last(p) == kind) p->len--;
    else put_at(p, at, (struct prog_token){ .kind = kind });
}

static void turn_sign(struct calc_prog *p) {
    if (!carry_on(p)) return;
    if (last(p) == PROG_NUM) p->tok[p->len - 1].v = view(p, 0 - view(p, p->tok[p->len - 1].v));
    else prefix(p, PROG_NEG);
}

static void swap(struct calc_prog *p) {
    if (!carry_on(p) || nesting(p) >= DEPTH_MAX) return;
    if (!ends(p)) { put(p, PROG_SWAP); return; }
    if (put_at(p, operand_start(p), (struct prog_token){ .kind = PROG_SWAP })) put(p, ')');
}

static void back(struct calc_prog *p) {
    if (p->done) { p->done = 0; p->result = UEXPR_OK; return; }
    if (!p->len) return;
    struct prog_token *t = &p->tok[p->len - 1];
    if (t->kind != PROG_NUM) { p->len--; return; }
    uint64_t v = view(p, t->v);
    if (signed_decimal(p)) v = (uint64_t)((int64_t)v / 10);
    else v = (v & uword_mask(p->mode.type.bits)) / (unsigned)p->mode.base;
    t->v = v;
    t->whole = 0;
    if (!v) p->len--;
}

static int equals(struct calc_prog *p) {
    if (p->done) return 0;
    while (p->len && !ends(p)) p->len--;
    if (!p->len) return 0;
    for (int d = depth_of(p); d > 0; d--) put(p, ')');
    answer_it(p);
    int sum = 0;
    for (int i = 0; i < p->len; i++) {
        int k = p->tok[i].kind;
        sum |= k == PROG_NOT || k == PROG_SWAP || binary_of(k);
    }
    return sum && p->result == UEXPR_OK;
}

int calc_prog_input(struct calc_prog *p, int key) {
    if (key >= '0' && key <= '9') { digit(p, (unsigned)(key - '0')); return 0; }
    if (key >= 'A' && key <= 'F') { digit(p, (unsigned)(key - 'A' + 10)); return 0; }
    if (binary_of(key)) { op(p, key); return 0; }
    switch (key) {
    case '(':
        open_operand(p);
        if (depth_of(p) < DEPTH_MAX) put(p, '(');
        break;
    case ')':
        if (!p->done && depth_of(p) > 0 && ends(p)) put(p, ')');
        break;
    case PROG_NOT:  prefix(p, PROG_NOT); break;
    case PROG_SIGN: turn_sign(p); break;
    case PROG_SWAP: swap(p); break;
    case PROG_ANS:
        if (!p->have_last) break;
        if (p->done && p->result == UEXPR_OK) { carry_on(p); break; }
        open_operand(p);
        number(p, p->last, 1);
        break;
    case PROG_BACK:  back(p); break;
    case PROG_CLEAR: clear(p); break;
    case '=': return equals(p);
    }
    return 0;
}

void calc_prog_set_mode(struct calc_prog *p, struct prog_mode m) {
    int same = m.type.bits == p->mode.type.bits && m.type.is_unsigned == p->mode.type.is_unsigned;
    p->mode = m;
    if (p->done && !same) answer_it(p);
}

int calc_prog_word(const struct calc_prog *p, uint64_t *out) {
    if (p->done) { *out = p->value; return p->result == UEXPR_OK; }
    *out = last(p) == PROG_NUM ? view(p, p->tok[p->len - 1].v) : 0;
    return last(p) != ')';
}

void calc_prog_flip(struct calc_prog *p, int bit) {
    uint64_t v;
    if (bit < 0 || bit >= p->mode.type.bits || !calc_prog_word(p, &v)) return;
    if (p->done) clear(p);
    if (last(p) == PROG_NUM) p->len--;
    number(p, v ^ 1ull << bit, 0);
}

int calc_prog_set_answer(struct calc_prog *p, uint64_t v) {
    clear(p);
    number(p, v, 0);
    if (!p->len) return 0;
    answer_it(p);
    return 1;
}

// --- as text --------------------------------------------------------------------

struct str { char *s; int len, cap; };

static int add(struct str *o, const char *t) {
    int n = (int)strlen(t);
    if (!UGROW(o->s, o->cap, o->len + n + 1)) return 0;
    memcpy(o->s + o->len, t, (size_t)n + 1);
    o->len += n;
    return 1;
}

void calc_prog_show_value(uint64_t v, struct prog_mode m, char out[PROG_SHOW_MAX]) {
    char t[UWORD_TEXT_MAX];
    uword_format(v, m.type, m.base, 1, t);
    int neg = t[0] == '-';
    strlcpy(out, neg ? MINUS : "", PROG_SHOW_MAX);
    strlcat(out, t + neg, PROG_SHOW_MAX);
}

static char *text(const struct calc_prog *p, int plain, int group) {
    struct str o = { 0 };
    int ok = add(&o, "");
    for (int i = 0; ok && i < p->len; i++) {
        const struct prog_token *t = &p->tok[i];
        const struct binary *b = binary_of(t->kind);
        char num[PROG_SHOW_MAX], digits[UWORD_TEXT_MAX];
        const char *s = b ? plain ? b->plain : b->shown : "";
        switch (b ? 0 : t->kind) {
        case PROG_NUM:
            s = num;
            if (plain) {
                uword_format(t->v, (struct uword_type){ 64, 1 }, 16, 0, digits);
                snprintf(num, sizeof num, "0x%s", digits);
            } else if (group) {
                calc_prog_show_value(t->v, p->mode, num);
            } else {
                uword_format(t->v, p->mode.type, p->mode.base, 0, digits);
                snprintf(num, sizeof num, "%s%s", digits[0] == '-' ? MINUS : "", digits + (digits[0] == '-'));
            }
            break;
        case PROG_NEG:  s = plain ? "-" : MINUS; break;
        case PROG_NOT:  s = plain ? "~" : "NOT "; break;
        case PROG_SWAP: s = plain ? "swap(" : "Swap("; break;
        case '(': s = "("; break;
        case ')': s = ")"; break;
        }
        ok = add(&o, s);
    }
    if (!ok) { free(o.s); return NULL; }
    return o.s;
}

char *calc_prog_show(const struct calc_prog *p, int group) { return text(p, 0, group); }
char *calc_prog_plain(const struct calc_prog *p) { return text(p, 1, 0); }

// --- and back -------------------------------------------------------------------

static int digit_of(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
}

// `n` digits at `s` onto the end of *v; 0 when one is not a digit, or it passes `most`.
static int read_digits(const char *s, int n, int base, uint64_t most, uint64_t *v) {
    for (int i = 0; i < n; i++) {
        int d = digit_of(s[i]);
        if (d >= base || *v > (most - (uint64_t)d) / (uint64_t)base) return 0;
        *v = *v * (uint64_t)base + (uint64_t)d;
    }
    return n > 0;
}

static int word_run(const char *s) {
    int n = 0;
    while (isalnum((unsigned char)s[n])) n++;
    return n;
}

// A gap between a number's groups at `s`: spaces, the no-break ones, or the
// locale's own separator. Its length.
static int group_gap(const char *s, int base) {
    static const char *const GAPS[] = { " ", "\xC2\xA0", "\xE2\x80\xAF", "'", "_" };
    char sep = base == 10 ? localeconv()->thousands_sep[0] : 0;
    if (sep && *s == sep) return 1;
    for (unsigned i = 0; i < sizeof GAPS / sizeof GAPS[0]; i++)
        if (!strncmp(s, GAPS[i], strlen(GAPS[i]))) return (int)strlen(GAPS[i]);
    return 0;
}

// The number at `s`, its groups and its C suffix too: the length it takes, or
// 0 for none. `neg` says a '-' stands before it, which allows a decimal one more.
static int read_number(const struct calc_prog *p, const char *s, int neg, uint64_t *v) {
    int base = p->mode.base, n = word_run(s), at = 0;
    if (s[0] == '0' && n > 2) {
        char c = (char)(s[1] | 0x20);
        int b = c == 'x' ? 16 : c == 'o' ? 8 : c == 'b' && base != 16 ? 2 : 0;
        // 0B1 in hex is the number B1, but for one written as only C would.
        if (c == 'b' && base == 16 && s[1] == 'b' && (int)strspn(s + 2, "01") == n - 2) b = 2;
        if (b) { base = b; at = 2; }
    }
    int end = n;
    while (end > at && strchr("uUlL", s[end - 1])) end--;
    uint64_t most = uword_mask(p->mode.type.bits);
    if (base == 10 && !p->mode.type.is_unsigned) most = (most >> 1) + (uint64_t)neg;
    *v = 0;
    if (!read_digits(s + at, end - at, base, most, v)) return 0;
    if (end != n) return n;
    int size = base == 16 || base == 2 ? 4 : 3;
    if (end - at > size) return n;   // written with no groups
    // The locale's own mark is between digits however it groups: 12,34,567.
    char sep = base == 10 ? localeconv()->thousands_sep[0] : 0;
    for (int gap; (gap = group_gap(s + n, base)); ) {
        int run = word_run(s + n + gap);
        uint64_t more = *v;
        if (run != size && !(sep && s[n] == sep)) break;
        if (!read_digits(s + n + gap, run, base, most, &more)) break;
        *v = more;
        n += gap + run;
    }
    return n;
}

static const struct { const char *text; int kind; } SIGNS[] = {
    { "<<", PROG_LSH }, { ">>", PROG_RSH }, { "&", PROG_AND }, { "|", PROG_OR }, { "^", PROG_XOR },
    { "~", PROG_NOT }, { "%", PROG_MOD }, { "*", '*' }, { "/", '/' }, { "+", '+' }, { "-", '-' },
    { "(", '(' }, { ")", ')' }, { "\xC3\x97", '*' }, { "\xC2\xB7", '*' }, { "\xC3\xB7", '/' }, { MINUS, '-' },
};
static const struct { const char *word; int kind; } NAMES[] = {
    { "and", PROG_AND }, { "or", PROG_OR }, { "xor", PROG_XOR }, { "not", PROG_NOT }, { "mod", PROG_MOD },
    { "lsh", PROG_LSH }, { "rsh", PROG_RSH }, { "rol", PROG_ROL }, { "ror", PROG_ROR }, { "swap", PROG_SWAP },
};

// The token at *s, stepped over; its kind, or 0 for nothing a sum holds.
static int read_token(const struct calc_prog *p, const char **s, uint64_t *v) {
    int n = word_run(*s);
    for (unsigned i = 0; n && i < sizeof NAMES / sizeof NAMES[0]; i++) {
        if ((int)strlen(NAMES[i].word) != n || strncasecmp(*s, NAMES[i].word, (size_t)n)) continue;
        *s += n;
        if (NAMES[i].kind != PROG_SWAP) return NAMES[i].kind;
        while (**s == ' ') ++*s;
        return *(*s)++ == '(' ? PROG_SWAP : 0;
    }
    if (n) {
        int neg = p->len > 0 && last(p) == PROG_NEG;
        n = read_number(p, *s, neg, v);
        *s += n;
        return n ? PROG_NUM : 0;
    }
    for (unsigned i = 0; i < sizeof SIGNS / sizeof SIGNS[0]; i++) {
        size_t len = strlen(SIGNS[i].text);
        if (strncmp(*s, SIGNS[i].text, len)) continue;
        *s += len;
        return SIGNS[i].kind;
    }
    return 0;
}

// `s` as a whole sum into the empty `p`, read in its mode; *equals is set for
// one trailing '='. 0 when it is not one.
static int parse(struct calc_prog *p, const char *s, int *equals_sign) {
    for (;;) {
        s += strspn(s, " \t\r\n");
        if (*s == '=' && !s[1 + strspn(s + 1, " \t\r\n")]) { *equals_sign = 1; break; }
        if (!*s) break;
        uint64_t v = 0;
        int kind = read_token(p, &s, &v);
        if (!kind) return 0;
        if (!ends(p) && kind == '+') continue;   // a sign that says nothing
        if (!ends(p) && kind == '-') kind = PROG_NEG;
        if (kind == PROG_NUM && signed_decimal(p) && last(p) == PROG_NEG && v) {   // as digit() has it
            p->len--;
            v = 0 - v;
        }
        if (opens(kind) && depth_of(p) >= DEPTH_MAX) return 0;
        if (!put_at(p, p->len, (struct prog_token){ kind, 0, kind == PROG_NUM ? view(p, v) : 0 })) return 0;
    }
    uint64_t v;
    return p->len && work_out(p, &v) != UEXPR_SYNTAX;
}

int calc_prog_recall(struct calc_prog *p, const char *plain, struct prog_mode m, uint64_t value) {
    struct calc_prog t;
    int eq = 0;
    calc_prog_init(&t);
    t.mode = (struct prog_mode){ 16, { 64, 1 } };
    if (!parse(&t, plain, &eq)) { calc_prog_free(&t); return 0; }
    free(p->tok);
    p->tok = t.tok;
    p->len = t.len;
    p->cap = t.cap;
    p->mode = m;
    p->done = p->have_last = 1;
    p->result = UEXPR_OK;
    p->value = p->last = value;
    return 1;
}

int calc_prog_paste(struct calc_prog *p, const char *s) {
    struct calc_prog t;
    int eq = 0;
    calc_prog_init(&t);
    t.mode = p->mode;
    // After an operand a sign is what joins them: 7, then -3 pasted, is 4.
    int join = 0;
    s += strspn(s, " \t\r\n");
    if (!p->done && ends(p)) {
        int minus = !strncmp(s, MINUS, strlen(MINUS)) ? (int)strlen(MINUS) : *s == '-';
        join = minus ? '-' : *s == '+' ? '+' : 0;
        s += minus ? minus : *s == '+';
    }
    int ok = parse(&t, s, &eq);
    ok = ok && (p->done || depth_of(p) + nesting(&t) <= DEPTH_MAX) && UGROW(p->tok, p->cap, p->len + t.len + 1);
    if (ok) {
        if (join) put(p, join);
        else if (!p->done && last(p) == PROG_NUM && !p->tok[p->len - 1].v) p->len--;   // a 0 typed first
        open_operand(p);
        for (int i = 0; i < t.len; i++) put_at(p, p->len, t.tok[i]);
    }
    calc_prog_free(&t);
    return !ok ? 0 : eq ? 2 : 1;
}
