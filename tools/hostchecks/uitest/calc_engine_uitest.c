// uitest-app: userland/apps/apps/calculator
//
// CALCULATOR'S SUM, KEY BY KEY (apps/calculator/calc_engine.h), with no
// window: what each key does to the text, and the answers of whole sums.
// The arithmetic itself is uexpr_hostcheck.py's, against Python; this is the
// promise on top of it -- whatever is pressed, the text stays a sum somebody
// could finish -- so the last part presses keys at random and requires every
// `=` to be an answer or a real reason, never "Not a sum".
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uitest.h"
#include "apps/apps/calculator/calc_engine.h"
#include "apps/apps/calculator/calc_history.h"

static struct calc c;

// A capital or a sign here is a key with no character of its own.
static int key_of(char k) {
    static const struct { char k; int key; } KEYS[] = {
        { 'Q', CALC_SQRT }, { 'K', CALC_CBRT }, { 'A', CALC_ABS }, { 'L', CALC_LN }, { 'G', CALC_LOG },
        { 'S', CALC_SIN }, { 'O', CALC_COS }, { 'T', CALC_TAN }, { 'I', CALC_ASIN }, { 'J', CALC_ACOS },
        { 'U', CALC_ATAN }, { 'p', CALC_PI }, { 'e', CALC_E }, { 'r', CALC_SQUARE }, { '~', CALC_INVERSE },
        { '#', CALC_CUBE }, { 'X', CALC_EXP }, { 'D', CALC_TEN }, { 'R', CALC_ROOT },
    };
    for (unsigned i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++)
        if (KEYS[i].k == k) return KEYS[i].key;
    return k;
}
#define SQ "r"   // x²

static int type(const char *keys) {
    int keep = 0;
    calc_input(&c, 'C');
    for (; *keys; keys++) keep = calc_input(&c, key_of(*keys));
    return keep;
}

// `keys` leave the sum reading `want`.
static void sum(const char *keys, const char *want) {
    type(keys);
    char *s = calc_plain(&c);
    utest_checkf(s && !strcmp(s, want), "%s leaves %s (got %s)", keys, want, s ? s : "NULL");
    free(s);
}

// `keys` end in an answer reading `want`, or the reason.
static void answer(const char *keys, const char *want) {
    type(keys);
    char v[CALC_SHOW_MAX] = "(no answer)";
    if (c.done && c.result == UEXPR_OK) calc_copy_value(c.value, v);
    const char *got = c.done && c.result != UEXPR_OK ? calc_why(c.result) : v;
    utest_checkf(!strcmp(got, want), "%s gives %s (got %s)", keys, want, got);
}

static void shows(const char *expr, int group, const char *want) {
    char *s = calc_show(expr, NULL, group);
    utest_checkf(s && !strcmp(s, want), "%s is shown as \"%s\" (got \"%s\")", expr, want, s ? s : "NULL");
    free(s);
}

// Pasting `text` after `before` was typed leaves `want`; NULL: refused, nothing changed.
static void pastes(const char *before, const char *text, const char *want) {
    type(before);
    char *was = calc_plain(&c);
    int took = calc_paste(&c, text);
    char *s = calc_plain(&c);
    utest_checkf(!strcmp(s, want ? want : was) && !took == !want, "pasting \"%s\" onto \"%s\" leaves %s (got %s)",
                 text, before, want ? want : was, s);
    free(was);
    free(s);
}

int main(void) {
    uitest_begin("calc_engine", "Calculator's sum: what each key does to it");
    if (!calc_init(&c)) return 1;

    // Numbers.
    sum("007", "7");       sum("1.2.3", "1.23");    sum(".5", "0.5");
    sum("1234567890123456", "123456789012345");     // fifteen digits, what a double holds
    // Operators: a second replaces the first; a minus after × or ÷ is a sign.
    sum("5+*3", "5*3");    sum("5*-3", "5*-3");     sum("5*-+3", "5+3");
    sum("5--3", "5-3");    sum("+3", "0+3");        sum("-3", "-3");
    sum("--3", "-3");      sum("5+-3", "5-3");
    // Brackets: opened as an operand, closed only when open and filled.
    sum("2(3+4)5", "2*(3+4)*5"); sum("3)", "3");    sum("(+3", "(3");  sum("()", "(");
    // Percent ends a number.
    sum("50%2", "50%*2");  sum("5%%", "5%");        sum("%", "");
    // The sign key turns the last number, and back.
    sum("5+3s", "5+-3");   sum("5+3ss", "5+3");     sum("5*s3", "5*-3");
    sum("2*(3+4)s", "2*-(3+4)"); sum("s7", "-7");   sum("15%s", "-15%");
    // Backspace: a character, and from an answer back to its sum.
    sum("12+3BB", "12");   sum("7+3=", "7+3");      sum("7+3=B", "7+3"); sum("7+3=BB4", "7+4");
    sum("B", "");
    // What = leaves of an unfinished sum.
    sum("(5+", "(5+");     sum("(5+=", "(5)");      sum("5*(=", "5");

    // Answers, and carrying on from one.
    answer("7+3=", "10");          answer("2+3*4=", "14");      answer("1920*1.25=", "2400");
    answer("249-15%=", "211.65");  answer("84/292*100=", "28.7671232877");
    answer("0.1+0.2=", "0.3");     answer("7+3=*2=", "20");     answer("7+3=5=", "5");
    answer("1/3=*3=", "1");        answer("5-8=s=", "3");       answer("0-3=^2=", "9");
    answer("200=%=", "2");         answer("2^10=", "1024");
    answer("5/0=", "Cannot divide by zero");
    answer("999999999999999*9=", "9E15");
    answer("2^0.5=", "1.4142135624");
    answer("5/0=+", "Cannot divide by zero");   // an operator cannot carry an error on
    type("5/0=");
    calc_input(&c, '7');
    utest_check(!c.done && !strcmp(c.expr, "7"), "a digit after an error starts a new sum");
    sum("1/3=B", "1/3");           sum("5-8=s+1", "3+1");       sum("0-3=^2", "(-3)^2");
    sum("6*7=+B", "42");           sum("6*7=+BB", "4");

    // The scientific keys. A function brings its bracket, after a number a times.
    sum("S30", "sin(30");  sum("2S30", "2*sin(30"); sum("S30)4", "sin(30)*4");
    sum("2p", "2*pi");     sum("p2", "pi*2");       sum("pe", "pi*e");       sum("5!3", "5!*3");
    sum("!", "");          sum("5+!", "5+");        sum("X2", "e^(2");       sum("3D2", "3*10^(2");
    sum("27R3", "27^(+1/3"); sum("R", "0^(+1/");   sum("27R+", "27^(+1/");
    // An operator closes a root on its degree; brackets make a longer one.
    sum("27R3+1", "27^(+1/3)+1"); sum("27R3^2", "(27^(+1/3))^2"); sum("4R-2*3", "4^(+1/-2)*3"); sum("9R(1+1", "9^(+1/(1+1");
    // A power key raises what was last typed, whole.
    sum("5+3" SQ, "5+3^(+2)"); sum("3" SQ "4", "3^(+2)*4"); sum("3##", "(3^(+3))^(+3)");
    sum("2^3" SQ, "(2^3)^(+2)"); sum("5*2^-3" SQ, "5*(2^-3)^(+2)"); sum("5*Q9)" SQ, "5*sqrt(9)^(+2)");
    sum("8~", "8^(+-1)");   sum("+" SQ, "0+");       sum("3" SQ "s", "-3^(+2)"); sum("3" SQ "ss", "3^(+2)");
    sum("5*S30)s", "5*-sin(30)"); sum("2^3s", "2^-3");
    // What binds tighter than a power, or as tight, takes the whole of it.
    answer("3r!=", "362880");      answer("5r%=", "0.25");      answer("5~%=", "0.002");
    answer("3#^3=", "19683");      answer("3#R3=", "3");        sum("2^3!", "2^3!");
    // ...but typed brackets are what they say: 2^(3)^2 is 2^9.
    answer("2^(3)^2=", "512");     answer("2^(4)^2=", "65536");   answer("2^(3)!=", "64");
    // An exponent, and one nobody finished.
    sum("1.5E-3", "1.5E-3"); sum("1.5E3s", "1.5E-3"); sum("1.5E3ss", "1.5E3"); sum("E5", "1E5");
    sum("5E+3", "5+3");    sum("5E-+3", "5+3");     sum("5E.3", "5E3");      sum("5E1234", "5E123");
    sum("5ES", "5*sin(");  sum("5E=", "5");         sum("(5E-)", "(5)");     sum("5E3E", "5E3");
    // Backspace takes back what one key typed.
    sum("2*S30BBB", "2*"); sum("2pB", "2*");        sum("3" SQ "B", "3");    sum("8~B", "8");
    sum("8^(2)B", "8^(2");  sum("27R3BB", "27^(+1"); sum("27R3BBB", "27^(");
    sum("5!B", "5");       sum("XB", "e^");         sum("5E-B", "5E");
    // = closes and trims.
    sum("5*S=", "5");      sum("X=", "e");          sum("27R=", "27^(+1)");   sum("S30=", "sin(30)");

    answer("Q3" SQ "+4" SQ ")*S30=", "2.5"); answer("27R3=", "3");  answer("27R3+1=", "4");  answer("64R3=!=", "24");  answer("8/2~=", "16");
    answer("5!=", "120");          answer("3##=", "19683");     answer("Q1s=", "Not defined");
    answer("20!=", "2.4329020082E18"); answer("1/D11=", "1E-11"); answer("171!=", "Too large to show");
    answer("I0.5=", "30");         answer("X1)=", "2.7182818285"); answer("1.5E3s=", "0.0015");
    answer("T90=", "Not defined");
    type("S90=");
    calc_set_angle(&c, UEXPR_RADIANS);
    utest_checkf(c.done && c.value > 0.89 && c.value < 0.9 && c.last == c.value, "a sum on show is worked out again in the new unit (%f)",
                 c.value);
    answer("Sp=", "0");            answer("J0=", "1.5707963268");
    calc_set_angle(&c, UEXPR_DEGREES);
    // Its text has the answer in it rounded: 7*Ans was worked out from the whole of it.
    calc_recall(&c, "sin(142857142857143)", 0.25);
    calc_set_angle(&c, UEXPR_DEGREES);
    utest_checkf(c.value == 0.25, "a remembered sum keeps its answer while the unit stays (%f)", c.value);
    // The Ans key: the newest answer, wherever the sum is.
    answer("7+3=2*@=", "20");      answer("7+3=@+1=", "11");    answer("1/3=3*@=", "1");
    sum("7+3=S@", "sin(10");       sum("2-5=@" SQ, "(-3)^(+2)");  sum("2-5=@!", "(-3)!");
    sum("7+3=s+@", "(-10)+10");    sum("7+3=s+@+@", "(-10)+10+10");
    answer("1/3=s+@=", "0");       answer("1/3=s*2+@+@=", "0");  sum("2-5=s+@", "3+(-3)");     answer("0-1/3=s+@=", "0");
    type("5");
    calc_number(&c, 0.25);
    calc_input(&c, '+');
    calc_number(&c, -2);
    utest_checkf(!strcmp(c.expr, "5*0.25+(-2)"), "a number typed whole is an operand of its own (got %s)", c.expr);

    // What is worth remembering: a sum, not a number.
    utest_check(type("7+3=") == 1, "a sum is remembered");
    utest_check(type("15%=") == 1, "...a percent too");
    utest_check(type("7=") == 0 && type("-7=") == 0, "a lone number is not");
    utest_check(type("S30=") == 1 && type("5!=") == 1, "a function or a factorial is");
    utest_check(type("p=") == 0 && type("1E-5=") == 0, "but not a constant, nor an exponent's minus");
    utest_check(type("5/0=") == 0, "nor a sum with no answer");
    type("7+3=");
    utest_check(calc_input(&c, '=') == 0 && c.value == 10, "= again does nothing");

    // As shown.
    shows("1920*1.25", 0, "1920 \xC3\x97 1.25");
    shows("5--3/2%", 0, "5 \xE2\x88\x92 \xE2\x88\x92" "3 \xC3\xB7 2 %");
    shows("(1+2)^2", 0, "(1 + 2)^2");
    shows("3.", 1, "3.");
    shows("sqrt(3^(2)+4^(2))*sin(30)", 0, "\xE2\x88\x9A(3\xC2\xB2 + 4\xC2\xB2) \xC3\x97 sin(30)");
    shows("asin(1)-pi*8^(-1)", 0, "sin\xE2\x81\xBB\xC2\xB9(1) \xE2\x88\x92 \xCF\x80 \xC3\x97 8\xE2\x81\xBB\xC2\xB9");
    shows("27^(+1/3)+3^(+2)", 0, "27^(1 \xC3\xB7 3) + 3\xC2\xB2");
    shows("3^(2)^4", 0, "3^(2)^4");       // not 3²^4, which would read as (3²)^4
    shows("1234.5E-3", 1, "1234.5E\xE2\x88\x92" "3");
    char v[CALC_SHOW_MAX];
    calc_show_value(-1.5e-11, v);
    utest_checkf(!strcmp(v, "\xE2\x88\x92" "1.5 \xC3\x97 10\xE2\x81\xBB\xC2\xB9\xC2\xB9"), "a small answer is shown as × 10 to a power (got %s)", v);
    calc_show_value(1e20, v);
    utest_checkf(!strcmp(v, "1 \xC3\x97 10\xC2\xB2\xE2\x81\xB0"), "...and a large one (got %s)", v);

    pastes("", "1920 \xC3\x97 1.25", "1920*1.25");
    pastes("2*", "(3 + 4)", "2*(3+4)");
    pastes("7+3=", "12", "12");
    pastes("", "5 \xE2\x88\x92 \xE2\x88\x92" "3", "5--3");   // as Copy sum writes 5 - (-3)
    pastes("", "5*-3", "5*-3");
    pastes("", ".5+1", "0.5+1");
    // Everything calc_show() writes comes back, and an exponent as others write it.
    pastes("", "\xE2\x88\x9A(3\xC2\xB2 + 4\xC2\xB2) \xC3\x97 sin(30)", "sqrt(3^(+2)+4^(+2))*sin(30)");
    pastes("", "sin\xE2\x81\xBB\xC2\xB9(1) \xE2\x88\x92 \xCF\x80 \xC3\x97 8\xE2\x81\xBB\xC2\xB9", "asin(1)-pi*8^(+-1)");
    pastes("2*", "1.5 \xC3\x97 10\xE2\x81\xBB\xC2\xB9\xC2\xB9", "2*1.5*10^(+-11)");
    pastes("", "2^(3)^2", "2^(3)^2");   pastes("", "2^3\xC2\xB2", "2^3^(+2)"); pastes("", "8^(1/3+1)", "8^(1/3+1)");
    pastes("4", "1/0 abc", NULL);       pastes("4", "1/0", "41/0");
    pastes("", "1.5e-11", "1.5E-11");    pastes("", "6.02E+23", "6.02E23");  pastes("", "2*e", "2*e");
    pastes("", "atan(1)", "atan(1)");    pastes("", "5!", "5!");
    pastes("9", "sin", NULL);            pastes("9", "2pi", NULL);           pastes("9", "sing(3)", NULL);
    pastes("9", "@+1", NULL);            pastes("9", "\xC2\xB2", NULL);
    pastes("9", "rm -rf", NULL);
    pastes("9", "3d", NULL);
    pastes("9", "1.2.3", NULL);
    pastes("9", "2+", NULL);
    pastes("", "1234567890123456789/10", NULL);
    pastes("", "", NULL);
    type("");
    utest_check(calc_paste(&c, "6*7=\n") == 2 && !c.done, "a sum pasted with its = asks for the ="  );

    // A HISTORY THAT CANNOT BE SAVED -- a folder is in the file's place --
    // keeps every sum in the window all the same.
    #define STATE "/home/user/.local/state/calculator/"
    static struct calc_history h;
    uitest_file(STATE "history/in-the-way", "");
    int r1 = calc_history_add(&h, &(struct calc_hist_item){ .expr = "1+1", .value = 2 });
    int r2 = calc_history_add(&h, &(struct calc_hist_item){ .expr = "2+2", .value = 4 });
    utest_checkf(r1 < 0 && r2 < 0 && h.count == 2 && !calc_history_load(&h) && h.count == 2,
                 "two sums that cannot be saved are both kept (%d, %d; %d sums)", r1, r2, h.count);

    calc_recall(&c, "7*6", 42);
    calc_input(&c, '+');
    char *s = calc_plain(&c);
    utest_check(s && !strcmp(s, "42+"), "a remembered sum's answer is carried on from");
    free(s);

    // ANY KEYS AT ALL: every = is an answer or a reason a person can read.
    static const char KEYS[] = "0123456789.+-*/^%()=sBC123(-!E@QKALGSOTIJUpe~#XDRr)";
    srand(7);
    int bad = 0, answers = 0;
    calc_input(&c, 'C');
    for (int i = 0; i < 400000; i++) {
        char k = KEYS[(unsigned)rand() % (sizeof KEYS - 1)];
        calc_input(&c, key_of(k));
        if (c.len > 60) calc_input(&c, '=');
        if (!c.done) continue;
        answers += c.result == UEXPR_OK;
        if (c.result == UEXPR_SYNTAX && !bad++) printf("  not a sum: %s\n", c.expr);
        if (c.len > 60) calc_input(&c, 'C');
    }
    utest_checkf(!bad && answers > 1000, "400000 random keys never make a sum that is not one (%d are, %d answers)", bad, answers);
    calc_free(&c);
    return uitest_end();
}
