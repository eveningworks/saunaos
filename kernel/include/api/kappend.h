#ifndef KAPPEND_H
#define KAPPEND_H

#include <stdarg.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

// TEXT BUILT PIECE BY PIECE, with the counting done here.
//
//     char line[80];
//     struct k_text t;
//     K_TEXT_OVER(&t, line);
//     for (...) k_append(&t, "%s%s", t.len ? ", " : "", name[i]);
//
// It replaces `n += snprintf(buf + n, cap - n, ...)`: snprintf() returns
// the length it WANTED, so one piece cut off puts `n` past `cap`, `cap - n`
// wraps to a huge size, and the next piece is written past the buffer.
//
// Over a buffer of the caller's, a full text keeps what fitted, sets `cut`
// and takes nothing more, so a later short piece never lands after a gap.
// Ring 3 has a kind that GROWS (base/uappend.h), added to the same way.
// Linux's seq_buf is the shape.
struct k_text {
    char *s;              // NUL-terminated from the start; NULL only in a growing one still empty
    size_t len, cap;      // len < cap, unless both are 0
    int cut;              // something did not fit, or memory ran out
    int (*grow)(struct k_text *t, size_t need);   // make cap >= need, or 0; NULL: a fixed buffer
};

// Over `cap` bytes at `buf`; what was there is gone.
void k_text_init(struct k_text *t, char *buf, size_t cap);

// Over an ARRAY, its size taken from it. A pointer, whose sizeof is 8,
// does not compile.
#define K_TEXT_OVER(t, array)                                                            \
    k_text_init((t), (array), sizeof(array) +                                            \
                0 * sizeof(char[1 - 2 * __builtin_types_compatible_p(__typeof__(array),  \
                                                                     __typeof__(&(array)[0]))]))

// Each adds one piece: 1, or 0 when it did not all fit.
int k_append(struct k_text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int k_vappend(struct k_text *t, const char *fmt, va_list ap) __attribute__((format(printf, 2, 0)));
int k_append_n(struct k_text *t, const char *s, size_t n);   // `n` bytes as they are

#ifdef __cplusplus
}
#endif
#endif
