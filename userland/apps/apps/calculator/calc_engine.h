#ifndef CALC_ENGINE_H
#define CALC_ENGINE_H

// THE SUM BEING TYPED, and what a key does to it -- nothing about windows,
// so it runs on the host (tools/hostchecks/uitest/calc_engine_uitest.c).
//
// A sum is TEXT in base/uexpr.h's language ("1920*1.25", '.' always), and
// `=` is uexpr_calc(). So a key only ever edits text, and calc_input()'s
// one promise is that the text stays a sum somebody could finish: a digit
// after a bracket gets its × put in, a second operator replaces the first,
// a bracket nobody opened does not close.
//
// THE PREVIOUS ANSWER IN A SUM IS UEXPR_ANS, not its digits: 1/3, then ×3,
// is 1. calc_show() writes the digits.
//
// A SQUARE IS "^(+2)", with its bracket, so the digit after it starts a new
// number instead of making it ^24; calc_show() writes such a power small and
// high, and Backspace takes it back whole, as it does "sin(". THE PLUS SAYS A
// KEY TYPED IT, for no key can put one there: x² then ^ is (x²)^, where a
// typed 2^(3)^2 is uexpr's 2^9. A root's "^(+1/" is the same: an operator
// after its degree closes it.
#include "base/uexpr.h"

// The keys that are not a character of their own.
enum calc_key {
    CALC_SQRT = 0x80, CALC_CBRT, CALC_ABS, CALC_LN, CALC_LOG,
    CALC_SIN, CALC_COS, CALC_TAN, CALC_ASIN, CALC_ACOS, CALC_ATAN,
    CALC_PI, CALC_E,
    CALC_SQUARE, CALC_CUBE, CALC_INVERSE,        // of what was last typed
    CALC_EXP, CALC_TEN, CALC_ROOT,               // e^( 10^( and ^(+1/
};

struct calc {
    char *expr;                 // never NULL after calc_init(); "" is the bare 0
    int len, cap;
    double ans;                 // what UEXPR_ANS in `expr` stands for
    double last;                // the newest answer, for the Ans key...
    int have_last;              // ...once there is one
    enum uexpr_angle angle;     // calc_set_angle()
    int done;                   // `=` was pressed: `result` and `value` answer `expr`
    enum uexpr_result result;
    double value;
};

// 0 when out of memory.
int  calc_init(struct calc *c);
void calc_free(struct calc *c);

// One key: 0-9 . + - * / ^ % ( ) as themselves, and
//   '='  work it out        'C'  start again
//   'B'  take one character back -- from an answer, back to its sum
//   's'  turn the last number's sign
//   '!' factorial   'E' times ten to the   UEXPR_ANS the newest answer
// and enum calc_key. Anything else does nothing. 1 when it was the `=` that gave an answer to a
// sum worth remembering (a lone number is not one).
int calc_input(struct calc *c, int key);

// A number typed whole: a random one.
void calc_number(struct calc *c, double v);

// The one number on show: an answer, or a number typed and nothing else. 0 for
// a sum not worked out, or an error.
int calc_lone_number(const struct calc *c, double *out);

// The unit of sin, cos and tan. A sum already worked out is worked out again:
// its answer stands under the new unit's name.
void calc_set_angle(struct calc *c, enum uexpr_angle angle);
// Does the unit matter to this sum?
int calc_uses_angle(const char *expr);

// A remembered sum with its answer, as if just worked out. 0 when out of memory.
int calc_recall(struct calc *c, const char *expr, double value);

// The sum with the previous answer written out: what is remembered. free() it.
char *calc_plain(const struct calc *c);

// A sum in uexpr's language as a person reads it: × ÷ −, spaces round what
// joins two numbers, the locale's decimal mark and, with `group`, its
// thousands. `ans` as uexpr_calc()'s. free() it; NULL when out of memory.
char *calc_show(const char *expr, const double *ans, int group);
#define CALC_SHOW_MAX 64
// An answer the same way, grouped.
void calc_show_value(double v, char out[CALC_SHOW_MAX]);
// ...and without grouping, a plain '-': what Copy puts on the clipboard.
void calc_copy_value(double v, char out[CALC_SHOW_MAX]);
// Why there is no answer, as a sentence.
const char *calc_why(enum uexpr_result r);

// Text from somewhere else, typed: onto the sum, or over an answer. It may be
// written as calc_show() writes one, or plainly. 0 with nothing changed when
// it is not a whole sum the keys can type (a number past 15 digits); 2 when it
// ended in a `=`, still to be pressed; else 1.
int calc_paste(struct calc *c, const char *text);

#endif
