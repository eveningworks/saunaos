#include "base/uappend.h"
#include <stdlib.h>
#include <string.h>

#define FIRST 128   // the first allocation, in bytes

static int grow(struct k_text *t, size_t need) {
    size_t cap = t->cap ? t->cap : FIRST;
    while (cap < need) {
        if (cap > (size_t)-1 / 2) return 0;
        cap *= 2;
    }
    char *s = realloc(t->s, cap);
    if (!s) return 0;
    if (!t->s) s[0] = '\0';
    t->s = s;
    t->cap = cap;
    return 1;
}

void uappend_grow(struct k_text *t) {
    k_text_init(t, 0, 0);
    t->grow = grow;
}

char *uappend_take(struct k_text *t) {
    char *s = t->s;
    if (t->cut) { free(s); s = 0; }
    else if (!s) s = strdup("");
    uappend_grow(t);
    return s;
}

void uappend_free(struct k_text *t) {
    free(t->s);
    uappend_grow(t);
}
