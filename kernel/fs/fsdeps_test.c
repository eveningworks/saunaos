// The input list's set (kernel/fs/fsdeps.c), on a list of the test's own,
// so it runs without `fsdeps=1`.
#include "ktest.h"
#include "fsdeps.h"
#include "heap.h"
#include "kfmt.h"
#include "string.h"

// The whole text, NUL-terminated, kmalloc'd.
static char *text_of(struct fsdeps *d) {
    char *out = kmalloc(d->len + 1);
    if (!out) return 0;
    uint64_t got = fsdeps_set_copy(d, 0, out, d->len);
    out[got] = 0;
    return out;
}

KTEST("fsdeps", "each path once, in first-seen order, across the set's growth") {
    struct fsdeps d = {0};
    spin_lock_name(&d.lock, "fsdeps_test");

    fsdeps_set_note(&d, "/bin/a");
    fsdeps_set_note(&d, "/etc/b");
    fsdeps_set_note(&d, "/bin/a");          // seen
    fsdeps_set_note(&d, "/bin/ab");         // a longer path sharing a prefix is its own
    fsdeps_set_note(&d, "/bin");            // so is a shorter one
    fsdeps_set_note(&d, "");                // nothing
    char *t = text_of(&d);
    KTEST_ASSERT(t != 0);
    KTEST_ASSERT(!k_strcmp(t, "/bin/a\n/etc/b\n/bin/ab\n/bin\n"));
    kfree(t);
    KTEST_ASSERT_EQ(d.count, 4u);

    // Past the first set (4096 slots) and the first text (64 KiB): every
    // path is still found once after the rehash.
    char p[32];
    for (int round = 0; round < 2; round++)
        for (int i = 0; i < 6000; i++) {
            k_snprintf(p, sizeof p, "/data/file%d", i);
            fsdeps_set_note(&d, p);
        }
    KTEST_ASSERT_EQ(d.count, 4u + 6000u);
    KTEST_ASSERT(!d.incomplete);
    t = text_of(&d);
    KTEST_ASSERT(t != 0);
    KTEST_ASSERT(k_strstr(t, "/data/file0\n") != 0);
    KTEST_ASSERT(k_strstr(t, "\n/data/file5999\n") != 0);
    kfree(t);

    // A read from a position is the rest of the text, never a mix.
    char head[8];
    KTEST_ASSERT_EQ(fsdeps_set_copy(&d, 7, head, 6), 6u);
    KTEST_ASSERT(!k_memcmp(head, "/etc/b", 6));
    KTEST_ASSERT_EQ(fsdeps_set_copy(&d, d.len, head, 6), 0u);

    // A path the list cannot name makes the whole list untrustworthy.
    fsdeps_set_note(&d, "/odd\nname");
    KTEST_ASSERT(d.incomplete);
    t = text_of(&d);
    KTEST_ASSERT(t != 0);
    KTEST_ASSERT(k_strstr(t, "\n!incomplete\n") != 0);
    KTEST_ASSERT(k_strstr(t, "/odd") == 0);
    kfree(t);

    fsdeps_set_free(&d);
}
