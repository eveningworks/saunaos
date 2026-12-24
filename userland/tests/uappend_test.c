// base/uappend.h, k_append()'s text that grows; the fixed kind has KTESTs.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/uappend.h"
#include "base/utest.h"

static int refuse(struct k_text *t, size_t need) { (void)t; (void)need; return 0; }

int main(void) {
    utest_begin("uappend_test", "base/uappend.h: a text that grows", UTEST_VERDICT_FILE);
    struct k_text t;
    uappend_grow(&t);
    char *s = uappend_take(&t);
    utest_check(s && !*s, "nothing added is the empty string");
    free(s);

    int ok = 1;
    size_t want = 0;
    for (int i = 0; i < 5000; i++) {
        char w[16];
        want += (size_t)snprintf(w, sizeof w, "%d,", i);   // unbounded-ok: a length summed, no offset into `w`
        ok &= i & 1 ? k_append(&t, "%d,", i) : k_append_n(&t, w, strlen(w));
    }
    utest_checkf(ok && t.len == want && !t.cut, "5000 pieces, %zu bytes", want);
    s = uappend_take(&t);
    char *p = s;
    for (int i = 0; ok && i < 5000; i++) ok = strtol(p, &p, 10) == i && *p++ == ',';
    utest_check(s && ok && !*p, "each where it belongs");
    free(s);

    char *big = malloc(100001);
    if (big) {
        memset(big, 'b', 100000);
        big[100000] = '\0';
        utest_check(k_append(&t, "%s", big) && t.len == 100000 && strlen(t.s) == 100000, "one piece of 100000 bytes");
        free(big);
    }
    int (*grow)(struct k_text *, size_t) = t.grow;
    size_t len = t.len;
    t.grow = refuse;
    while (t.len + 6 < t.cap) k_append(&t, "12345");
    len = t.len;
    utest_check(!k_append(&t, "0123456789") && t.cut && t.len == len && strlen(t.s) == len,
                "no memory: the piece is left out whole");
    utest_check(!k_append(&t, "x") && t.len == len, "and nothing lands after the gap");
    t.grow = grow;
    utest_check(!uappend_take(&t) && !t.len && !t.cut, "uappend_take() says it is not whole");
    utest_check(k_append(&t, "again") && !strcmp(t.s, "again"), "the text starts over");
    uappend_free(&t);
    return utest_end();
}
