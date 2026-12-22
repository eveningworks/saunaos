#ifndef ULIB_UWORD_H
#define ULIB_UWORD_H

// A MACHINE WORD of 8, 16, 32 or 64 bits, signed or not, read as a C
// integer of that size and written in hex, decimal or octal -- what the
// Calculator's Programmer mode counts in and ui/uui_wordview.h shows.
//
// A word travels as a uint64_t, and only its low `bits` count: the rest is
// whatever a wider reading of it had, which uword_view() replaces.
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct uword_type {
    int bits;          // 8, 16, 32 or 64
    int is_unsigned;
};

static inline uint64_t uword_mask(int bits) { return bits >= 64 ? ~0ull : (1ull << bits) - 1; }

// `v` converted to the type, then widened back to 64 bits as C widens it: by
// the sign when it has one.
static inline uint64_t uword_view(uint64_t v, struct uword_type t) {
    v &= uword_mask(t.bits);
    return !t.is_unsigned && v >> (t.bits - 1) & 1 ? v | ~uword_mask(t.bits) : v;
}

// 64 bits in octal is 22 digits and 7 separators; 40 always holds one.
#define UWORD_TEXT_MAX 40

// `v` in `base` 16, 10 or 8, capitals, no prefix. A negative one is "-2" in
// decimal and its two's complement in the others. With `group`, spaced in
// fours (hex) or threes (octal), and in decimal as the locale groups.
void uword_format(uint64_t v, struct uword_type t, int base, int group, char out[UWORD_TEXT_MAX]);

#ifdef __cplusplus
}
#endif

#endif // ULIB_UWORD_H
