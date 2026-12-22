// uitest-app: userland/apps/apps/calculator
//
// CALCULATOR'S PROGRAMMER SUM, KEY BY KEY (apps/calculator/calc_prog.h), with
// no window. The arithmetic is asked of THE COMPILER: a sum written once in C
// is both pasted as text and worked out by gcc, so C's precedence and
// wrapping are C's own word and not this file's; then random sums in every
// word size, against a second evaluator over C's own integer types. Last,
// random keys: whatever is pressed, `=` never meets a sum that is not one.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uitest.h"
#include "apps/apps/calculator/calc_engine.h"
#include "apps/apps/calculator/calc_history.h"
#include "apps/apps/calculator/calc_prog.h"

#pragma GCC diagnostic ignored "-Wparentheses"
#pragma GCC diagnostic ignored "-Woverflow"

static struct calc_prog p;

static void mode(int base, int bits, int is_unsigned) {
    calc_prog_set_mode(&p, (struct prog_mode){ base, { bits, is_unsigned } });
}

// A lower-case letter here is a key with no character of its own.
static int key_of(char k) {
    static const struct { char k; int key; } KEYS[] = {
        { 'l', PROG_ROL }, { 'r', PROG_ROR }, { 'w', PROG_SWAP }, { 's', PROG_SIGN }, { 'n', PROG_ANS },
        { 'b', PROG_BACK }, { 'c', PROG_CLEAR },
    };
    for (unsigned i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++)
        if (KEYS[i].k == k) return KEYS[i].key;
    return k;
}

static int type(const char *keys) {
    int keep = 0;
    calc_prog_input(&p, PROG_CLEAR);
    for (; *keys; keys++) keep = calc_prog_input(&p, key_of(*keys));
    return keep;
}

static void reads(const char *what, const char *want) {
    char *s = calc_prog_show(&p, 0);
    utest_checkf(s && !strcmp(s, want), "%s leaves \"%s\" (got \"%s\")", what, want, s ? s : "NULL");
    free(s);
}
static void sum(const char *keys, const char *want) { type(keys); reads(keys, want); }

static void answered(const char *what, const char *want) {
    char v[PROG_SHOW_MAX] = "(no answer)";
    if (p.done && p.result == UEXPR_OK) uword_format(p.value, p.mode.type, p.mode.base, 0, v);
    const char *got = p.done && p.result != UEXPR_OK ? calc_why(p.result) : v;
    utest_checkf(!strcmp(got, want), "%s gives %s in base %d, %d bits%s (got %s)", what, want, p.mode.base, p.mode.type.bits,
                 p.mode.type.is_unsigned ? " unsigned" : "", got);
}
static void answer(const char *keys, const char *want) { type(keys); answered(keys, want); }

static void pastes(const char *before, const char *text, const char *want) {
    type(before);
    char *was = calc_prog_show(&p, 0);
    int took = calc_prog_paste(&p, text);
    char *s = calc_prog_show(&p, 0);
    utest_checkf(!strcmp(s, want ? want : was) && !took == !want, "pasting \"%s\" onto \"%s\" leaves \"%s\" (got \"%s\")", text,
                 before, want ? want : was, s);
    free(was);
    free(s);
}

static void same_as_c(const char *text, uint64_t want) {
    type("");
    int took = calc_prog_paste(&p, text);
    calc_prog_input(&p, '=');
    utest_checkf(took && p.result == UEXPR_OK && p.value == want, "%s is C's %llx (got %llx, %s)", text, (unsigned long long)want,
                 (unsigned long long)p.value, took ? calc_why(p.result) : "refused");
}
#define C(e) same_as_c(#e, (uint64_t)(e))

// --- the second evaluator: Dijkstra's two stacks, over C's own types ---------------

static int level_of(int op) {
    switch (op) {
    case '|': return 0;
    case '^': return 1;
    case '&': return 2;
    case '<': case '>': case PROG_ROL: case PROG_ROR: return 3;
    case '+': case '-': return 4;
    default: return 5;
    }
}

#define APPLY(T, U, bits) do {                                                              \
    T x = (T)a, y = (T)b;                                                                   \
    int n = (int)((U)y % bits);                                                             \
    switch (op) {                                                                           \
    case '+': return (uint64_t)(int64_t)(T)((U)x + (U)y);                                   \
    case '-': return (uint64_t)(int64_t)(T)((U)x - (U)y);                                   \
    case '*': return (uint64_t)(int64_t)(T)((uint64_t)(U)x * (uint64_t)(U)y);               \
    case '/': return (uint64_t)(int64_t)(T)((__int128)x / y);                               \
    case '%': return (uint64_t)(int64_t)(T)((__int128)x % y);                               \
    case '&': return (uint64_t)(int64_t)(T)(x & y);                                         \
    case '|': return (uint64_t)(int64_t)(T)(x | y);                                         \
    case '^': return (uint64_t)(int64_t)(T)(x ^ y);                                         \
    case '<': return (uint64_t)(int64_t)(T)((unsigned __int128)(U)x << (int)y);             \
    case '>': return (uint64_t)(int64_t)(T)((__int128)x >> (int)y);                         \
    case PROG_ROL: return (uint64_t)(int64_t)(T)(((unsigned __int128)(U)x << n) | ((U)x >> (bits - 1 - n) >> 1)); \
    case PROG_ROR: return (uint64_t)(int64_t)(T)(((U)x >> n) | ((unsigned __int128)(U)x << (bits - n)));          \
    }                                                                                       \
    return 0;                                                                               \
} while (0)

static uint64_t apply(struct uword_type t, int op, uint64_t a, uint64_t b) {
    if (t.is_unsigned) {
        if (t.bits == 8) { a = (uint8_t)a; b = (uint8_t)b; }
        if (t.bits == 16) { a = (uint16_t)a; b = (uint16_t)b; }
        if (t.bits == 32) { a = (uint32_t)a; b = (uint32_t)b; }
    }
    if (t.is_unsigned) switch (t.bits) {
    case 8:  APPLY(uint8_t, uint8_t, 8);
    case 16: APPLY(uint16_t, uint16_t, 16);
    case 32: APPLY(uint32_t, uint32_t, 32);
    default: APPLY(uint64_t, uint64_t, 64);
    }
    switch (t.bits) {
    case 8:  APPLY(int8_t, uint8_t, 8);
    case 16: APPLY(int16_t, uint16_t, 16);
    case 32: APPLY(int32_t, uint32_t, 32);
    default: APPLY(int64_t, uint64_t, 64);
    }
}

// `n` numbers joined by the operators between them.
static uint64_t second_opinion(struct uword_type t, const uint64_t *num, const int *op, int n) {
    uint64_t vals[16];
    int ops[16], nv = 0, no = 0;
    vals[nv++] = num[0];
    for (int i = 0; i <= n - 1; i++) {
        while (no && (i == n - 1 || level_of(ops[no - 1]) >= level_of(op[i]))) {
            uint64_t b = vals[--nv], a = vals[--nv];
            vals[nv++] = apply(t, ops[--no], a, b);
        }
        if (i == n - 1) break;
        ops[no++] = op[i];
        vals[nv++] = num[i + 1];
    }
    return vals[0];
}

static uint64_t random_word(void) {
    uint64_t v = 0;
    for (int i = 0; i < 5; i++) v = v << 15 ^ (uint64_t)rand();
    return rand() % 3 ? v : v >> rand() % 64;
}

static void random_sums(void) {
    static const int OPS[] = { '+', '-', '*', '/', '%', '&', '|', '^', '<', '>', PROG_ROL, PROG_ROR };
    int bad = 0, sums = 0;
    srand(11);
    for (int i = 0; i < 200000; i++) {
        struct uword_type t = { 8 << rand() % 4, rand() % 2 };
        uint64_t num[8] = { 0 };
        int op[8], n = 2 + rand() % 6;
        p.mode = (struct prog_mode){ 16, t };
        calc_prog_input(&p, PROG_CLEAR);
        for (int k = 0; k < n; k++) {
            op[k] = OPS[rand() % 12];
            num[k] = random_word();
            if (k) {
                int was = op[k - 1];
                // The second opinion has C's undefined ones no better than C does.
                if (was == '<' || was == '>') num[k] = (uint64_t)(rand() % t.bits);
                if (was == '/' || was == '%') num[k] |= 1;
                calc_prog_input(&p, was);
            }
            num[k] = uword_view(num[k], t);
            char digits[UWORD_TEXT_MAX];
            uword_format(num[k], t, 16, 0, digits);
            for (const char *d = digits; *d; d++) calc_prog_input(&p, *d);
        }
        calc_prog_input(&p, '=');
        // A shift by a worked-out count, or a division by a worked-out 0, is the fixed cases'.
        int skip = p.result != UEXPR_OK;
        for (int k = 0; k + 1 < n; k++)
            if ((op[k] == '<' || op[k] == '>' || op[k] == '/' || op[k] == '%') && k + 2 < n && level_of(op[k + 1]) > level_of(op[k])) skip = 1;
        if (skip) continue;
        sums++;
        uint64_t want = second_opinion(t, num, op, n);
        if (p.value == want || bad++ > 3) continue;
        char *s = calc_prog_show(&p, 0);
        printf("  %s, %d bits%s: %llx, wanted %llx\n", s, t.bits, t.is_unsigned ? " unsigned" : "", (unsigned long long)p.value,
               (unsigned long long)want);
        free(s);
    }
    utest_checkf(!bad && sums > 100000, "%d random sums in every word are a second evaluator's (%d are not)", sums, bad);
}

int main(void) {
    uitest_begin("calc_prog", "Calculator's Programmer sum: what each key does to it, C's own answers");
    calc_prog_init(&p);

    // Digits: the base's own, no more than the word holds.
    mode(16, 64, 0);
    sum("00FF", "FF");      sum("DEADBEEFDEADBEEF1", "DEADBEEFDEADBEEF");
    mode(8, 64, 0);
    sum("1798", "17");      sum("A7", "7");
    mode(16, 8, 0);
    sum("FF1", "FF");
    mode(10, 64, 0);
    sum("1A2", "12");       sum("9223372036854775808", "922337203685477580");  sum("9223372036854775807", "9223372036854775807");
    sum("-9223372036854775808", "\xE2\x88\x92" "9223372036854775808");
    mode(10, 8, 0);
    sum("128", "12");       sum("-128", "\xE2\x88\x92" "128");  sum("-1299", "\xE2\x88\x92" "12");  sum("12s8", "\xE2\x88\x92" "128");
    mode(10, 8, 1);
    sum("255", "255");      sum("256", "25");                   answer("1s=", "255");
    // The keys: an operator replaces one, a minus after another is a sign, a bracket brings its times.
    mode(16, 64, 0);
    sum("A&|F", "A OR F");  sum("A&-F", "A AND \xE2\x88\x92" "F"); sum("A+-F", "A \xE2\x88\x92 F");
    sum("+F", "0 + F");     sum("2(3+4)5", "2 \xC3\x97 (3 + 4) \xC3\x97 5"); sum("3)", "3"); sum("()", "(");
    sum("(+3", "(3");       sum("A&~|F", "A OR F");
    // NOT, Swap and the sign: of what was last typed, or of what comes.
    sum("~F", "NOT F");     sum("F~", "NOT F");       sum("F~~", "F");       sum("~~F", "F");
    sum("A+F~", "A + NOT F"); sum("(A+F)~", "NOT (A + F)"); sum("(A+F)s", "\xE2\x88\x92(A + F)"); sum("(A+F)ss", "(A + F)");
    sum("wF", "Swap(F");    sum("1234w", "Swap(1234)"); sum("A&1234w", "A AND Swap(1234)"); sum("w5w)", "Swap(Swap(5))");
    // Backspace: a digit, or what one key typed; from an answer its sum.
    sum("A0<4bb", "A0");    sum("A0bb", "");          sum("w5bb", "");       sum("A+5=b", "A + 5"); sum("A+5=+b", "F");
    mode(10, 64, 0);
    sum("-12b", "\xE2\x88\x92" "1");
    // = trims and closes.
    mode(16, 64, 0);
    sum("(5+(=", "(5)");    sum("w5=", "Swap(5)");    sum("~=", "");

    // Answers, and carrying on from one.
    answer("(A0|F)<4=", "AF0");  answer("A0|F=<4=", "AF0");  answer("7+3=5=", "5");  answer("2+3=3*n=", "F");
    answer("2+3=n+1=", "6");     answer("5/0=", "Cannot divide by zero"); answer("5%0=", "Cannot divide by zero");
    answer("5/0=+", "Cannot divide by zero");
    answer("1234w=", "3412000000000000"); answer("1<40=", "0");   answer("1<(0-1)=", "Not defined");
    answer("1s>40=", "FFFFFFFFFFFFFFFF"); answer("FF~=", "FFFFFFFFFFFFFF00");
    answer("8000000000000000/1s=", "8000000000000000"); answer("8000000000000000%1s=", "0");
    mode(16, 16, 0);
    answer("1234w=", "3412");    answer("1234l4=", "2341");  answer("1234r4=", "4123");  answer("1234l14=", "2341");
    answer("8000>4=", "F800");   answer("FFFF+1=", "0");
    mode(16, 16, 1);
    answer("8000>4=", "800");
    mode(16, 8, 0);
    answer("81w=", "81");        answer("81l1=", "3");       answer("80/1s=", "80");

    // The compiler's.
    mode(10, 64, 0);
    C(1 + 2 << 3);          C(1 | 6 ^ 3 & 5);         C(255 & 15 << 2 + 1);    C(7 - 3 - 2);
    C(100 / 7 / 2);         C(-7 / 2);                C(-7 % 3);               C(-8 >> 1);
    C(~5 & 0xFF);           C(~(1l << 40));           C(- - 5);                C(-~5);
    C(~-5);                 C(2 * -3 + 4);            C((1 + 2) * (3 | 4) % 5); C(64 >> 1 << 2);
    C(1l << 2 << 3 >> 1);   C(0xFFFFFFFFFFFFFFFFul);  C(0x7FFFFFFFFFFFFFFF);   C(0b1011 ^ 0x3);
    C(6 ^ 3 | 8 & 12);      C(5 - -3);                C(1 << 3 - 1);           C(240 | 15 & 60 ^ 7);
    random_sums();

    // ANOTHER WAY TO READ IT loses nothing: base and size, typed or worked out.
    mode(16, 64, 0);
    type("12345+1=");
    mode(10, 8, 0);
    reads("12345+1 in 8 bits, decimal,", "69 + 1");
    answered("...its answer again", "70");
    mode(16, 64, 0);
    reads("...and back", "12345 + 1");
    answered("...and back", "12346");
    type("80");
    mode(10, 8, 0);
    reads("80 in 8 bits, decimal,", "\xE2\x88\x92" "128");
    mode(10, 8, 1);
    reads("...unsigned", "128");
    type("200/3=");
    mode(10, 8, 0);
    answered("200/3 signed", "-18");

    // The word on show, and its bits.
    mode(16, 64, 0);
    uint64_t v = 9;
    type("A+");
    utest_check(calc_prog_word(&p, &v) && v == 0, "after an operator the word is 0");
    calc_prog_flip(&p, 63);
    reads("...its top bit turned", "A + 8000000000000000");
    calc_prog_flip(&p, 63);
    calc_prog_flip(&p, 4);
    calc_prog_input(&p, '1');
    reads("...back, bit 4, and a 1 typed after", "A + 101");
    type("7+3=");
    calc_prog_flip(&p, 0);
    utest_check(!p.done && calc_prog_word(&p, &v) && v == 11, "a bit of an answer turned is a number of its own");
    type("(5)");
    calc_prog_flip(&p, 0);
    utest_check(!calc_prog_word(&p, &v), "after a closed bracket there is none");
    reads("...and nothing to turn", "(5)");
    type("5/0=");
    utest_check(!calc_prog_word(&p, &v), "nor after an error");
    mode(16, 8, 0);
    type("1");
    calc_prog_flip(&p, 8);
    reads("a bit past the word", "1");

    // Pasted: as shown, as C has it, in any base.
    mode(16, 64, 0);
    pastes("", "0xFFFFF000UL & ~0xfff", "FFFFF000 AND NOT FFF"); pastes("", "A0 OR F << 4", "A0 OR F << 4");
    pastes("", "FFFF 8000 0000 0000", "FFFF800000000000");       pastes("", "0xffff_8000", "FFFF8000");
    pastes("", "0b1010 1111", "AF");       pastes("", "0o17", "F");          pastes("", "0B1", "B1");
    pastes("", "swap(1234) rol 4", "Swap(1234) RoL 4");         pastes("", "NOT 5", "NOT 5");
    pastes("2*", "3+4", "2 \xC3\x97 3 + 4"); pastes("0", "FF", "FF");        pastes("5", "FF", "5 \xC3\x97 FF");
    pastes("7+3=", "FF", "FF");             pastes("7", "-3", "7 \xE2\x88\x92 3"); pastes("7", " +3+1", "7 + 3 + 1");
    pastes("7*", "-3", "7 \xC3\x97 \xE2\x88\x92" "3"); pastes("7", "- -3", "7 \xE2\x88\x92 \xE2\x88\x92" "3"); pastes("7", "-", NULL);
    pastes("9", "1.5", NULL);              pastes("9", "hello", NULL);       pastes("9", "5 5", NULL);
    pastes("9", "1FFFFFFFFFFFFFFFF", NULL); pastes("9", "5+", NULL);         pastes("9", "(5", NULL);
    pastes("9", "", NULL);                 pastes("9", "swap 5", NULL);      pastes("9", "=", NULL);
    mode(10, 64, 0);
    pastes("", "0xFF", "255");             pastes("", "-9223372036854775808", "\xE2\x88\x92" "9223372036854775808");
    pastes("9", "9223372036854775808", NULL); pastes("9", "FF", NULL);       pastes("", "1 000 000", "1000000");
    type("");
    utest_check(calc_prog_paste(&p, "6*7=\n") == 2 && !p.done, "a sum pasted with its = asks for the =");

    // Brackets go no deeper than what is read back, whoever closes them.
    type("5");
    for (int i = 0; i < 200; i++) calc_prog_input(&p, PROG_SWAP);
    calc_prog_input(&p, '=');
    char *deep = calc_prog_plain(&p);
    uint64_t five = p.value;
    utest_check(p.result == UEXPR_OK && calc_prog_recall(&p, deep, p.mode, five), "5 swapped 200 times is a sum that is read back");
    type("((((");
    char *before = calc_prog_plain(&p);
    int deeper = calc_prog_paste(&p, deep);
    char *after = calc_prog_plain(&p);
    utest_check(!deeper && !strcmp(before, after), "...and not pasted inside more of them");
    free(deep);
    free(before);
    free(after);

    // What is worth remembering, and the history's text there and back.
    utest_check(type("7+3=") == 1 && type("7~=") == 1 && type("7w=") == 1, "a sum, a NOT and a Swap are remembered");
    utest_check(type("7=") == 0 && type("-7=") == 0 && type("5/0=") == 0, "a number is not, nor a sum with no answer");
    mode(10, 32, 0);
    type("-5%3~w+(2l7)*1=");
    char *plain = calc_prog_plain(&p), *shown = calc_prog_show(&p, 0);
    uint64_t was = p.value;
    calc_prog_input(&p, PROG_CLEAR);
    utest_checkf(calc_prog_recall(&p, plain, p.mode, was), "%s is read back", plain);
    reads("...it", shown);
    calc_prog_set_mode(&p, (struct prog_mode){ 16, { 32, 1 } });
    calc_prog_set_mode(&p, (struct prog_mode){ 10, { 32, 0 } });
    utest_check(p.value == was, "...and comes to the same worked out again");
    utest_check(!calc_prog_recall(&p, "0x5 +", p.mode, 5) && p.value == was, "what is no sum is not read, and changes nothing");
    free(plain);
    free(shown);

    // The file keeps how each was read.
    static struct calc_history h, again;
    struct calc_hist_item a = { .expr = "0xA0 | 0xF<<0x4", .is_prog = 1, .mode = { 8, { 16, 1 } }, .word = 0xF0 };
    struct calc_hist_item b = { .expr = "1+1", .value = 2 }, c = { .expr = "sin(1)", .value = 0.8, .radians = 1 };
    utest_check(!calc_history_add(&h, &a) && !calc_history_add(&h, &b) && !calc_history_add(&h, &c), "three kinds of sum are saved");
    utest_check(calc_history_load(&again) && again.count == 3, "...and read");
    const struct calc_hist_item *it = &again.item[2];
    utest_checkf(again.count == 3 && it->is_prog && it->mode.base == 8 && it->mode.type.bits == 16 && it->mode.type.is_unsigned &&
                 it->word == 0xF0 && !strcmp(it->expr, a.expr) && !again.item[1].is_prog && again.item[1].value == 2 && again.item[0].radians,
                 "...each as it was");
    static char file[512];
    uitest_read_file("/home/user/.local/state/calculator/history", file, sizeof file);
    utest_checkf(strstr(file, "\t00000000000000f0 oct16u\n") != NULL, "...a word's line says so (%s)", file);

    // ANY KEYS AT ALL.
    static const char KEYS[] = "0123456789ABCDEF+-*/%&|^~<>()=lrwsnbc(~-";
    int bad = 0, answers = 0;
    srand(7);
    calc_prog_input(&p, PROG_CLEAR);
    for (int i = 0; i < 400000; i++) {
        calc_prog_input(&p, key_of(KEYS[(unsigned)rand() % (sizeof KEYS - 1)]));
        if (i % 50 == 0) mode((int[]){ 16, 10, 8 }[rand() % 3], 8 << rand() % 4, rand() % 2);
        if (i % 90 == 0) calc_prog_flip(&p, rand() % 64);
        if (p.len > 60) calc_prog_input(&p, '=');
        if (!p.done) continue;
        answers += p.result == UEXPR_OK;
        char *s = calc_prog_plain(&p);
        struct calc_prog r;
        calc_prog_init(&r);
        int ok = p.result != UEXPR_SYNTAX && s && calc_prog_recall(&r, s, p.mode, 0);
        if (ok && p.result == UEXPR_OK) {
            r.mode.type.bits = 0;   // so that this works it out
            calc_prog_set_mode(&r, p.mode);
            ok = r.result == UEXPR_OK && r.value == p.value;
        }
        if (!ok && bad++ < 3) printf("  %s\n", s);
        calc_prog_free(&r);
        free(s);
        if (p.len > 60) calc_prog_input(&p, PROG_CLEAR);
    }
    utest_checkf(!bad && answers > 1000, "400000 random keys: each = a sum, the same read back (%d not, %d answers)", bad, answers);
    calc_prog_free(&p);
    return uitest_end();
}
