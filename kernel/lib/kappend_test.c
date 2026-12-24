// Tests for kappend.c: the count never passes the buffer, whatever was cut.
#include "ktest.h"
#include "kappend.h"
#include "string.h"

static int eq(const char *a, const char *b) { return k_strcmp(a, b) == 0; }

KTEST("kappend", "pieces land one after another") {
    char b[32];
    struct k_text t;
    K_TEXT_OVER(&t, b);
    KTEST_ASSERT(eq(b, ""));
    KTEST_ASSERT(k_append(&t, "%d", 12));
    KTEST_ASSERT(k_append(&t, "%s%s", ", ", "ab"));
    KTEST_ASSERT(k_append_n(&t, "xyz", 2));
    KTEST_ASSERT(eq(b, "12, abxy"));
    KTEST_ASSERT_EQ(t.len, 8);
    KTEST_ASSERT(!t.cut);
}

KTEST("kappend", "a cut piece ends the text, and nothing is written past the buffer") {
    char b[16];
    k_memset(b, '#', sizeof b);
    struct k_text t;
    k_text_init(&t, b, 8);
    KTEST_ASSERT(k_append(&t, "12345"));
    KTEST_ASSERT(!k_append(&t, "%s", "abcdefghijkl"));   // wanted 12, had 2
    KTEST_ASSERT(t.cut);
    KTEST_ASSERT_EQ(t.len, 7);
    KTEST_ASSERT(eq(b, "12345ab"));
    KTEST_ASSERT(!k_append(&t, "z"));                    // what `cap - n` wrapping let through
    KTEST_ASSERT(!k_append_n(&t, "z", 1));
    KTEST_ASSERT(eq(b, "12345ab"));
    for (int i = 8; i < 16; i++) KTEST_ASSERT(b[i] == '#');
}

KTEST("kappend", "exactly full is not cut, and one byte more is") {
    char b[4];
    struct k_text t;
    K_TEXT_OVER(&t, b);
    KTEST_ASSERT(k_append(&t, "abc"));
    KTEST_ASSERT(!t.cut);
    KTEST_ASSERT(k_append(&t, "%s", ""));
    KTEST_ASSERT(!k_append(&t, "d"));
    KTEST_ASSERT(t.cut);
    KTEST_ASSERT(eq(b, "abc"));
}

KTEST("kappend", "a buffer of no bytes is never touched") {
    char b[1] = { '#' };
    struct k_text t;
    k_text_init(&t, b, 0);
    KTEST_ASSERT(!k_append(&t, "x"));
    KTEST_ASSERT(!k_append_n(&t, "x", 1));
    KTEST_ASSERT_EQ(t.len, 0);
    KTEST_ASSERT(b[0] == '#');
}
