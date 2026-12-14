// Tests for grubenv.c: the block GRUB reads back, and finding the rescue
// entry by its boot word rather than its title.
#include "ktest.h"
#include "grubenv.h"
#include "string.h"

static char g_blk[GRUBENV_SIZE + 1];

KTEST("grubenv", "set keeps the other variables, replaces its own, pads to 1024 with '#'") {
    const char *old = GRUBENV_HEAD "toy_mode=2560x1440\nnext_entry=0\n####";
    KTEST_ASSERT_EQ(grubenv_set(g_blk, old, "next_entry", "SaunaOS (previous kernel)"), 0);
    g_blk[GRUBENV_SIZE] = 0;
    KTEST_ASSERT(!k_strncmp(g_blk, GRUBENV_HEAD "toy_mode=2560x1440\nnext_entry=SaunaOS (previous kernel)\n#",
                            sizeof GRUBENV_HEAD - 1 + 19 + 37 + 1));
    KTEST_ASSERT_EQ(g_blk[GRUBENV_SIZE - 1], '#');
    KTEST_ASSERT(!k_strstr(g_blk, "next_entry=0"));
}

KTEST("grubenv", "a NULL value removes the variable; no old block starts a fresh one") {
    const char *old = GRUBENV_HEAD "a=1\nb=2\n#";
    KTEST_ASSERT_EQ(grubenv_set(g_blk, old, "a", 0), 0);
    g_blk[GRUBENV_SIZE] = 0;
    KTEST_ASSERT(!k_strncmp(g_blk, GRUBENV_HEAD "b=2\n#", sizeof GRUBENV_HEAD - 1 + 5));
    KTEST_ASSERT_EQ(grubenv_set(g_blk, 0, "x", "y"), 0);
    KTEST_ASSERT(!k_strncmp(g_blk, GRUBENV_HEAD "x=y\n#", sizeof GRUBENV_HEAD - 1 + 5));
}

KTEST("grubenv", "what GRUB escapes is refused, not stored") {
    KTEST_ASSERT_EQ(grubenv_set(g_blk, 0, "x", "a\nb"), -1);
    KTEST_ASSERT_EQ(grubenv_set(g_blk, 0, "x", "a\\b"), -1);
}

KTEST("grubenv", "the entry holding a word is found by that word, whatever its title, never by a comment") {
    const char *cfg =
        "set default=0\n"
        "# `kernel=previous` tells System Update which entry this is\n"
        "menuentry \"SaunaOS\" {\n    multiboot2 /kernel.bin bootpart=$bootpart\n}\n"
        "menuentry 'Old one' {\n    multiboot2 /kernel.old kernel=previous\n}\n";
    char t[64];
    KTEST_ASSERT_EQ(grubenv_entry_with(cfg, "kernel=previous", t, sizeof t), 1);
    KTEST_ASSERT(!k_strcmp(t, "Old one"));
    KTEST_ASSERT_EQ(grubenv_entry_with(cfg, "nosuchword", t, sizeof t), 0);
    KTEST_ASSERT_EQ(grubenv_entry_with(cfg, "kernel=previous", t, 4), 0);   // does not fit: refused
    // Only a comment names it: no entry.
    KTEST_ASSERT_EQ(grubenv_entry_with("# kernel=previous\nmenuentry 'A' {\n}\n", "kernel=previous", t, sizeof t), 0);
}
