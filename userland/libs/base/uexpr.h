#ifndef ULIB_UEXPR_H
#define ULIB_UEXPR_H

// A SUM TYPED AS TEXT -- "1920*1.25", "(3+4)^2/7" -- for a launcher's
// answer row, as KRunner's calculator runner and Windows' Start search
// give one. Pure code.
//
// + - * / and ^, parentheses, unary minus, decimals with a '.', `×` and
// `÷` for * and /, and one trailing '=' ("2+2="). The usual precedence;
// ^ binds tighter than a unary minus (-2^2 is -4) and groups to the
// right; its exponent must be a whole number.
//
// **A BARE NUMBER IS NOT A SUM**: there must be an operator, so a search
// for "1920" or "(5)" does not answer itself. Nor is anything that does
// not come out a finite number below 10^15 -- a division by zero, an
// overflow -- which uexpr_format() could not show to the digit.
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// 1 with *out set when `s` is a whole sum; 0 when it is not one.
int uexpr_eval(const char *s, double *out);

// `v` as a person reads a result: no exponent, no trailing zeros, as
// many decimals as a double holds for its size (at most 10), "-0" as
// "0". `cap` of 32 always holds it.
void uexpr_format(double v, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif // ULIB_UEXPR_H
