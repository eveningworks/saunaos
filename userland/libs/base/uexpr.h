#ifndef ULIB_UEXPR_H
#define ULIB_UEXPR_H

// A SUM TYPED AS TEXT -- "1920*1.25", "(3+4)^2/7" -- for a launcher's
// answer row, as KRunner's calculator runner and Windows' Start search
// give one, and for the Calculator. Pure code.
//
// + - * / and ^, parentheses, unary minus, decimals with a '.', `×` and
// `÷` for * and /, and one trailing '=' ("2+2="). The usual precedence;
// ^ binds tighter than a unary minus (-2^2 is -4) and groups to the
// right. 1.5E-3 is a number, with a capital E only.
//
// % IS A PERCENT, not a remainder, and what it is a percent OF depends on
// what is before it, as on every pocket calculator: a lone one added or
// subtracted is of the sum so far (249-15% is 211.65), anywhere else it is
// a hundredth (200*15% is 30). "10%3" is no sum.
//
// uexpr_eval() is the launcher's question, uexpr_calc() the Calculator's,
// which also knows NAMES: pi, e, n! and the functions sqrt( cbrt( abs(
// ln( log( sin( cos( tan( asin( acos( atan(. A launcher's text is words
// first, and has no angle unit to show, so there they are no sum.
// **TO THE FIRST A BARE NUMBER IS NOT A SUM**: there must be an operator (a
// % is not one), so a search
// for "1920" or "(5)" does not answer itself. Nor is anything that does
// not come out a finite number -- a division by zero, an overflow.
//
// A SUM THAT CANCELS TO A LAST BIT IS 0: 0.1+0.2-0.3 leaves 5.6E-17 in a
// double, and sin(180) in radians the like. Excel's rule for + and -.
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
    UEXPR_RANGE,     // past what a double holds, about 1.8E308
    UEXPR_DOMAIN,    // no such number: the root of -1, ln(0), tan of 90 degrees
};

enum uexpr_angle { UEXPR_DEGREES, UEXPR_RADIANS };

// THE PREVIOUS ANSWER, as a character in the text: `*ans` at full
// precision, so 1/3 and then *3 is 1 and not 0.9999999999.
#define UEXPR_ANS '@'

// `s` worked out, a bare number too; *out is set only with UEXPR_OK. `ans`
// is what UEXPR_ANS stands for; NULL makes that character a syntax error.
enum uexpr_result uexpr_calc(const char *s, const double *ans, enum uexpr_angle angle, double *out);

// `v` as a person reads a result: no trailing zeros, as many decimals as a
// double holds for its size (at most 10), "-0" as "0". From 10^15 up, and
// under 10^-6, with an exponent, "1.5E-11" -- which uexpr_calc() reads back.
// `cap` of 32 always holds it.
void uexpr_format(double v, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif // ULIB_UEXPR_H
