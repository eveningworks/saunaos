// Tests for kpath.c. Worth having beyond the usual reasons: the logic
// here replaced three separate resolvers that DISAGREED with each other
// (see kpath.h), so "which behavior is correct" is now a question with
// an answer written down in assertions rather than in whichever file
// you happened to read.
#include "ktest.h"
#include "kpath.h"
#include "string.h"

static int eq(const char *a, const char *b) { return k_strcmp(a, b) == 0; }

KTEST("kpath", "join inserts exactly one separator") {
    char b[64];
    char sbuf[KPATH_SCRATCH_FOR(64)];
    struct kpath_scratch sc = { sbuf, sizeof sbuf };

    KTEST_ASSERT(k_path_join("/bin", "ls", b, sizeof b));
    KTEST_ASSERT(eq(b, "/bin/ls"));
    KTEST_ASSERT(k_path_join("/bin/", "ls", b, sizeof b)); // trailing slash
    KTEST_ASSERT(eq(b, "/bin/ls"));
    KTEST_ASSERT(k_path_join("/", "ls", b, sizeof b));     // root, not "//ls"
    KTEST_ASSERT(eq(b, "/ls"));

    // An absolute name replaces the directory entirely.
    KTEST_ASSERT(k_path_join("/docs", "/etc/saunaos.conf", b, sizeof b));
    KTEST_ASSERT(eq(b, "/etc/saunaos.conf"));

    // Doesn't fit -> rejected, not truncated to the wrong file.
    char small[6];
    KTEST_ASSERT_EQ(k_path_join("/bin", "lspci", small, sizeof small), 0);
}

KTEST("kpath", "normalize collapses . .. and redundant slashes") {
    char b[64];
    char sbuf[KPATH_SCRATCH_FOR(64)];
    struct kpath_scratch sc = { sbuf, sizeof sbuf };

    KTEST_ASSERT(k_path_normalize("/a/./b/../c", b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/a/c"));
    KTEST_ASSERT(k_path_normalize("//a//b//", b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/a/b"));
    KTEST_ASSERT(k_path_normalize("/", b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/"));
    KTEST_ASSERT(k_path_normalize("/a/b/../..", b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/"));

    // ".." at the root clamps rather than escaping above it.
    KTEST_ASSERT(k_path_normalize("/../../etc", b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/etc"));
}

KTEST("kpath", "resolve is join+normalize, and relative is relative to base") {
    char b[64];
    char sbuf[KPATH_SCRATCH_FOR(64)];
    struct kpath_scratch sc = { sbuf, sizeof sbuf };

    KTEST_ASSERT(k_path_resolve("/docs", "notes.txt", b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/docs/notes.txt"));

    // The case the GUI Terminal used to get wrong: its own resolver
    // didn't handle "..", so this yielded /docs/../notes.txt there
    // while the physical shell yielded /notes.txt. One implementation
    // now, so one answer.
    KTEST_ASSERT(k_path_resolve("/docs", "../notes.txt", b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/notes.txt"));

    KTEST_ASSERT(k_path_resolve("/docs", "/etc/saunaos.conf", b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/etc/saunaos.conf"));

    // Empty input means "the base itself", normalized.
    KTEST_ASSERT(k_path_resolve("/docs//", "", b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/docs"));
    KTEST_ASSERT(k_path_resolve("/", 0, b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/"));
}

KTEST("kpath", "basename and dirname") {
    char b[64];
    char sbuf[KPATH_SCRATCH_FOR(64)];
    struct kpath_scratch sc = { sbuf, sizeof sbuf };

    KTEST_ASSERT(eq(k_path_basename("/docs/todo.txt"), "todo.txt"));
    KTEST_ASSERT(eq(k_path_basename("/todo.txt"), "todo.txt"));
    KTEST_ASSERT(eq(k_path_basename("todo.txt"), "todo.txt")); // no separator
    KTEST_ASSERT(eq(k_path_basename("/"), ""));

    KTEST_ASSERT(k_path_dirname("/docs/todo.txt", b, sizeof b));
    KTEST_ASSERT(eq(b, "/docs"));
    KTEST_ASSERT(k_path_dirname("/todo.txt", b, sizeof b)); // directly at root
    KTEST_ASSERT(eq(b, "/"));
    KTEST_ASSERT(k_path_dirname("todo.txt", b, sizeof b));  // no separator
    KTEST_ASSERT(eq(b, "/"));
}

KTEST("kpath", "a name from a disk is one component, or none") {
    char a[] = "../../etc/x", b[] = "..", c[] = ".", d[] = "", e[] = "plain.txt";
    KTEST_ASSERT(k_path_component_from_disk(a));
    KTEST_ASSERT(eq(a, ".._.._etc_x"));
    KTEST_ASSERT_EQ(k_path_component_from_disk(b), 0);
    KTEST_ASSERT_EQ(k_path_component_from_disk(c), 0);
    KTEST_ASSERT_EQ(k_path_component_from_disk(d), 0);
    KTEST_ASSERT(k_path_component_from_disk(e));
    KTEST_ASSERT(eq(e, "plain.txt"));
}

KTEST("kpath", "a path 200 folders deep normalizes, with '..' still clamped at the root") {
    // No depth bound: only the bytes are limited. 200 levels of "/d",
    // then one ".." too many for the root to absorb, then a leaf.
    enum { LEVELS = 200 };
    static char deep[LEVELS * 2 + LEVELS * 3 + 16];
    static char out[sizeof deep];
    static char sbuf[KPATH_SCRATCH_FOR(sizeof deep)];
    struct kpath_scratch sc = { sbuf, sizeof sbuf };
    size_t at = 0;
    for (int i = 0; i < LEVELS; i++) { deep[at++] = '/'; deep[at++] = 'd'; }
    deep[at] = '\0';
    KTEST_ASSERT(k_path_normalize(deep, out, sizeof out, &sc));
    KTEST_ASSERT_EQ((int)k_strlen(out), LEVELS * 2);
    KTEST_ASSERT(eq(out, deep));

    // ".." past the root: LEVELS + 1 of them, then "x" -- the extra one
    // clamps, so the answer is "/x", never above the root.
    for (int i = 0; i <= LEVELS; i++) { deep[at++] = '/'; deep[at++] = '.'; deep[at++] = '.'; }
    deep[at++] = '/'; deep[at++] = 'x'; deep[at] = '\0';
    KTEST_ASSERT(k_path_normalize(deep, out, sizeof out, &sc));
    KTEST_ASSERT(eq(out, "/x"));

    // Relative to a 200-deep base, ".." steps back exactly one level.
    deep[LEVELS * 2] = '\0';
    KTEST_ASSERT(k_path_resolve(deep, "../y", out, sizeof out, &sc));
    KTEST_ASSERT_EQ((int)k_strlen(out), LEVELS * 2);
    KTEST_ASSERT(out[LEVELS * 2 - 1] == 'y');
}

KTEST("kpath", "a path too long is rejected, not truncated") {
    char b[64];
    char sbuf[KPATH_SCRATCH_FOR(64)];
    struct kpath_scratch sc = { sbuf, sizeof sbuf };
    char small[8];
    KTEST_ASSERT_EQ(k_path_normalize("/docs/notes.txt", small, sizeof small, &sc), 0);
    // The answer is checked, not the working string: this collapses to
    // "/a" and fits.
    KTEST_ASSERT(k_path_normalize("/aaaaaaaaaaaa/../a", small, sizeof small, &sc));
    KTEST_ASSERT(eq(small, "/a"));

    // A scratch too small is refused, not worked around.
    char tiny[4];
    struct kpath_scratch tsc = { tiny, sizeof tiny };
    KTEST_ASSERT_EQ(k_path_normalize("/a/b", b, sizeof b, &tsc), 0);
}

KTEST("kpath", "the scratch sized for one letter resolves one letter") {
    char b[8];
    char sbuf[KPATH_SCRATCH_FOR(1)];
    struct kpath_scratch sc = { sbuf, sizeof sbuf };
    KTEST_ASSERT(k_path_resolve("/", "f", b, sizeof b, &sc));
    KTEST_ASSERT(eq(b, "/f"));
}

KTEST("kpath", "the dots a path ends in are read as it was written") {
    KTEST_ASSERT_EQ(k_path_end_dots("."), 1);
    KTEST_ASSERT_EQ(k_path_end_dots("./"), 1);
    KTEST_ASSERT_EQ(k_path_end_dots("/a/b/.//"), 1);
    KTEST_ASSERT_EQ(k_path_end_dots(".."), 2);
    KTEST_ASSERT_EQ(k_path_end_dots("a/../"), 2);
    KTEST_ASSERT_EQ(k_path_end_dots("./a"), 0);
    KTEST_ASSERT_EQ(k_path_end_dots(".a"), 0);
    KTEST_ASSERT_EQ(k_path_end_dots("a."), 0);
    KTEST_ASSERT_EQ(k_path_end_dots("..."), 0);
    KTEST_ASSERT_EQ(k_path_end_dots("/"), 0);
    KTEST_ASSERT_EQ(k_path_end_dots(""), 0);
}
