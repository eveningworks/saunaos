// The shim's few helpers: it may not call the C library (shim.h).
#include "shim.h"

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1

size_t lx_len(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int lx_cat(char *out, size_t cap, const char *a, const char *b, const char *c) {
    const char *part[3] = { a, b, c };
    size_t at = 0;
    for (int i = 0; i < 3; i++)
        for (const char *p = part[i]; p && *p; p++) {
            if (at + 1 >= cap) { out[at] = '\0'; return -ENAMETOOLONG; }
            out[at++] = *p;
        }
    out[at] = '\0';
    return 0;
}

int lx_starts(const char *s, const char *prefix) {
    while (*prefix) if (*s++ != *prefix++) return 0;
    return 1;
}

void lx_zero(void *p, size_t n) {
    for (size_t i = 0; i < n; i++) ((char *)p)[i] = 0;
}

void lx_copy(void *d, const void *s, size_t n) {
    for (size_t i = 0; i < n; i++) ((char *)d)[i] = ((const char *)s)[i];
}

const char *lx_num(int64_t v, char buf[24]) {
    uint64_t n = v < 0 ? 0 - (uint64_t)v : (uint64_t)v;
    int k = 23;
    buf[k] = '\0';
    do { buf[--k] = (char)('0' + n % 10); n /= 10; } while (n);
    if (v < 0) buf[--k] = '-';
    return buf + k;
}

void lx_say(const char *what, long n) {
    char line[160], num[24];
    if (lx_cat(line, sizeof line - 32, "saunaos-linux: ", what, " ") < 0) return;
    size_t at = lx_len(line);
    lx_cat(line + at, sizeof line - at, lx_num(n, num), "\n", 0);
    lx3(__NR_write, 2, line, lx_len(line));
}

// 0 free, 1 held, 2 held with a waiter -- rt/ulock.h's, on the raw futex.
void lx_lock(volatile int *l) {
    int c = 0;
    if (__atomic_compare_exchange_n(l, &c, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
    while (__atomic_exchange_n(l, 2, __ATOMIC_ACQUIRE)) lx4(__NR_futex, l, FUTEX_WAIT, 2, 0);
}

void lx_unlock(volatile int *l) {
    if (__atomic_exchange_n(l, 0, __ATOMIC_RELEASE) == 2) lx3(__NR_futex, l, FUTEX_WAKE, 1);
}

long lx_wait_word(volatile int *word, int seen) {
    return lx4(__NR_futex, word, FUTEX_WAIT, seen, 0);
}
