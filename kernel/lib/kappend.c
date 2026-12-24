// k_append() (kappend.h). Compiled twice, into the kernel and into libc.a,
// so it names nothing kernel-only.
#include "kappend.h"
#include "kfmt.h"
#include "string.h"

void k_text_init(struct k_text *t, char *buf, size_t cap) {
    t->s = buf;
    t->len = 0;
    t->cap = cap;
    t->cut = 0;
    t->grow = 0;
    if (cap) buf[0] = '\0';
}

// Is there room for `n` more bytes and the NUL? `cut` when there is not.
static int room(struct k_text *t, size_t n) {
    if (t->cut) return 0;
    if (n < t->cap - t->len) return 1;
    if (t->grow && n < (size_t)-1 - t->len && t->grow(t, t->len + n + 1)) return 1;
    t->cut = 1;
    return 0;
}

// What a piece that did not fit leaves: a growing text keeps whole pieces,
// a fixed one as much of this one as there is room for.
static size_t part(const struct k_text *t) {
    return t->grow || !t->cap ? 0 : t->cap - 1 - t->len;
}

int k_append_n(struct k_text *t, const char *s, size_t n) {
    if (t->cut) return 0;
    int whole = room(t, n);
    if (!whole) n = part(t);
    if (!n) return whole;
    k_memcpy(t->s + t->len, s, n);
    t->len += n;
    t->s[t->len] = '\0';
    return whole;
}

int k_vappend(struct k_text *t, const char *fmt, va_list ap) {
    if (t->cut) return 0;
    va_list again;
    va_copy(again, ap);
    size_t left = t->cap - t->len;
    size_t n = k_vsnprintf(left ? t->s + t->len : 0, left, fmt, ap);
    int whole = n < left;
    if (!whole) {
        whole = room(t, n);
        if (whole) {
            k_vsnprintf(t->s + t->len, t->cap - t->len, fmt, again);
        } else {
            n = part(t);
            if (left) t->s[t->len + n] = '\0';
        }
    }
    va_end(again);
    t->len += n;
    return whole;
}

int k_append(struct k_text *t, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int whole = k_vappend(t, fmt, ap);
    va_end(ap);
    return whole;
}
