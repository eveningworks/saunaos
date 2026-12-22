// A machine word as text; see uword.h.
#include "base/uword.h"
#include "base/unum.h"
#include <stdio.h>
#include <string.h>

void uword_format(uint64_t v, struct uword_type t, int base, int group, char out[UWORD_TEXT_MAX]) {
    v = uword_view(v, t);
    if (base == 10) {
        int neg = !t.is_unsigned && v >> 63;
        snprintf(out, UWORD_TEXT_MAX, "%s%llu", neg ? "-" : "", (unsigned long long)(neg ? 0 - v : v));
        if (group) unum_localize(out, UWORD_TEXT_MAX, UNUM_GROUP);
        return;
    }
    char digits[UWORD_TEXT_MAX];
    int n = snprintf(digits, sizeof digits, base == 16 ? "%llX" : "%llo", (unsigned long long)(v & uword_mask(t.bits)));
    int size = base == 16 ? 4 : 3, at = 0;
    for (int i = 0; i < n; i++) {
        if (group && i && (n - i) % size == 0) out[at++] = ' ';
        out[at++] = digits[i];
    }
    out[at] = '\0';
}
