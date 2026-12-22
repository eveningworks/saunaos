#ifndef ULIB_UEXPR_H
#define ULIB_UEXPR_H

// A SUM TYPED AS TEXT -- "1920*1.25", "(3+4)^2/7" -- for a launcher's
// answer row, as KRunner's calculator runner and Windows' Start search
// give one, and for the Calculator. Pure code.
//
// + - * / and ^, parentheses, unary minus, decimals with a '.', `×` and
// `÷` for * and /, and one trailing '=' ("2+2="). The usual precedence;
// ^ binds tighter than a unary minus (-2^2 is -4) and groups to the
// right; its exponent must be a whole number.
//
// % IS A PERCENT, not a remainder, and what it is a percent OF depends on
// what is before it, as on every pocket calculator: a lone one added or
// subtracted is of the sum so far (249-15% is 211.65), anywhere else it is
// a hundredth (200*15% is 30). "10%3" is no sum.
//
// uexpr_eval() is the launcher's question, uexpr_calc() the Calculator's.
// **TO THE FIRST A BARE NUMBER IS NOT A SUM**: there must be an operator (a
// % is not one), so a search
// for "1920" or "(5)" does not answer itself. Nor is anything that does
// not come out a finite number below 10^15 -- a division by zero, an
// overflow -- which uexpr_format() could not show to the digit.
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// 1 with *out set when `s` is a whole sum; 0 when it is not one.
int uexpr_eval(const char *s, double *out);

enum uexpr_result {
    UEXPR_OK,
    UEXPR_SYNTAX,    // not arithmetic, or not finished
    UEXPR_DIVZERO,
    UEXPR_RANGE,     // 10^15 or more either way: past what is shown to the digit
    UEXPR_POWER,     // an exponent that is not whole, or past 1024
};

// THE PREVIOUS ANSWER, as a character in the text: `*ans` at full
// precision, so 1/3 and then *3 is 1 and not 0.9999999999.
#define UEXPR_ANS '@'

// `s` worked out, a bare number too; *out is set only with UEXPR_OK. `ans`
// is what UEXPR_ANS stands for; NULL makes that character a syntax error.
enum uexpr_result uexpr_calc(const char *s, const double *ans, double *out);

// `v` as a person reads a result: no exponent, no trailing zeros, as
// many decimals as a double holds for its size (at most 10), "-0" as
// "0". `cap` of 32 always holds it.
void uexpr_format(double v, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif // ULIB_UEXPR_H
