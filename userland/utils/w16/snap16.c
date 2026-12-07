// snap16.c -- the snapshot byte stream (snap16.h).
#include "snap16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void snap16_fail(struct snap16_w *w, const char *why) {
    if (!w->err) snprintf(w->why, sizeof w->why, "%s", why);
    w->err = 1;
}

void snap16_put(struct snap16_w *w, const void *v, size_t n) {
    if (w->err || !n) return;
    if (w->n + n > w->cap) {
        size_t cap = w->cap ? w->cap : 1u << 20;
        while (cap < w->n + n) cap *= 2;
        uint8_t *p = realloc(w->p, cap);
        if (!p) { snap16_fail(w, "no memory for the snapshot"); return; }
        w->p = p;
        w->cap = cap;
    }
    memcpy(w->p + w->n, v, n);
    w->n += n;
}

void snap16_u32(struct snap16_w *w, uint32_t v) { snap16_put(w, &v, 4); }
void snap16_tag(struct snap16_w *w, const char *tag) { snap16_put(w, tag, 4); }

void snap16_str(struct snap16_w *w, const char *s) {
    snap16_u32(w, s ? (uint32_t)strlen(s) + 1 : 0);
    if (s) snap16_put(w, s, strlen(s));
}

uint32_t snap16_arena(struct snap16_w *w, const uint8_t *lin, uint32_t size, const void *p, const char *what) {
    if (!p) return 0;
    const uint8_t *b = p;
    if (!lin || b < lin || b >= lin + size) {
        char why[128];
        snprintf(why, sizeof why, "%s points outside the machine's memory", what);
        snap16_fail(w, why);
        return 0;
    }
    return (uint32_t)(b - lin) + 1;
}

void snap16_bad(struct snap16_r *r, const char *why) {
    if (!r->err) snprintf(r->why, sizeof r->why, "%s", why);
    r->err = 1;
}

void snap16_get(struct snap16_r *r, void *v, size_t n) {
    if (r->err || n > r->n - r->at) {
        snap16_bad(r, "the snapshot ends early");
        memset(v, 0, n);
        return;
    }
    memcpy(v, r->p + r->at, n);
    r->at += n;
}

uint32_t snap16_ru32(struct snap16_r *r) {
    uint32_t v;
    snap16_get(r, &v, 4);
    return v;
}

char *snap16_rstr(struct snap16_r *r) {
    uint32_t n = snap16_ru32(r);
    if (!n || r->err) return 0;
    if (n - 1 > r->n - r->at) { snap16_bad(r, "the snapshot ends early"); return 0; }
    char *s = malloc(n);
    if (!s) { snap16_bad(r, "no memory to restore the snapshot"); return 0; }
    memcpy(s, r->p + r->at, n - 1);
    s[n - 1] = 0;
    r->at += n - 1;
    return s;
}

int snap16_rtag(struct snap16_r *r, const char *tag) {
    char t[4];
    snap16_get(r, t, 4);
    if (r->err) return -1;
    if (memcmp(t, tag, 4)) {
        char why[64];
        snprintf(why, sizeof why, "the snapshot's %.4s section is missing", tag);
        snap16_bad(r, why);
        return -1;
    }
    return 0;
}

int snap16_rsize(struct snap16_r *r, size_t want, const char *what) {
    uint32_t got = snap16_ru32(r);
    if (r->err) return -1;
    if (got != want) {
        char why[128];
        snprintf(why, sizeof why, "it was made by a different version of w16 (%s)", what);
        snap16_bad(r, why);
        return -1;
    }
    return 0;
}

uint8_t *snap16_rarena(struct snap16_r *r, uint8_t *lin, uint32_t size, uint32_t v, uint32_t len) {
    if (!v) return 0;
    uint32_t off = v - 1;
    if (!lin || off >= size || size - off < len) {
        snap16_bad(r, "the snapshot names memory past the machine's");
        return 0;
    }
    return lin + off;
}
