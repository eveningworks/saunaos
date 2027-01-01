// base/ufileop.h's tree walks and move-with-replace on real files under
// /home/user, read back through sys_stat -- plus the name checks the File
// Manager leans on: ufileop_name_ok(), uarchive_name_safe() (the
// zip-slip refusal) and ufind_name_has() (the search box's match).
//
// THE TREE HAS MORE FOLDERS THAN THE WALK'S OLD FIXED QUEUE HELD (64,
// until 2026-11-04): a copy stopped at the 64th folder and a delete left
// the rest behind, each reported only as "FAILED".
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "rt/sys.h"
#include "base/utest.h"
#include "base/ufileop.h"
#include "base/uarchive.h"
#include "base/ufind.h"

#define DIR "/home/user/ufo-test"
enum { DIRS = 100 };

static struct ufileop g_s;   // static: tens of KB

static int exists(const char *p) {
    struct sys_stat st;
    return sys_stat(p, &st) == 0;
}

static void make(const char *p, const char *text) {
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { write(fd, text, strlen(text)); close(fd); }
}

static int holds(const char *p, const char *text) {
    char buf[32] = "";
    int fd = open(p, O_RDONLY);
    if (fd < 0) return 0;
    long n = read(fd, buf, sizeof buf - 1);
    close(fd);
    return n == (long)strlen(text) && !memcmp(buf, text, (size_t)n);
}

static int count_files(const char *root) {
    int n = 0;
    for (int i = 0; i < DIRS; i++) {
        char p[96];
        snprintf(p, sizeof p, "%s/d%03d/f.txt", root, i);
        n += exists(p);
    }
    return n;
}

static int cancel_now(void *ctx, const char *path, uint64_t done, uint64_t total) {
    (void)ctx; (void)path; (void)done; (void)total;
    return 0;
}

// Cancels too, once it has seen where the file being replaced went.
static int g_beside;
static int look_beside(void *ctx, const char *path, uint64_t done, uint64_t total) {
    (void)ctx; (void)path; (void)done; (void)total;
    g_beside = exists(".b.txt.replaced");
    return 0;
}

// Merge a folder onto its namesake, skip every file that is already there.
static int skip_files(void *ctx, const char *src, const char *dst, char *newname, int cap) {
    (void)ctx; (void)dst; (void)newname; (void)cap;
    struct sys_stat st;
    return sys_stat(src, &st) == 0 && st.is_dir ? UFILEOP_OVERWRITE : UFILEOP_SKIP;
}

// Keep both for the first conflict, Replace for the rest.
static int g_asked;
static int both_then_replace(void *ctx, const char *src, const char *dst, char *newname, int cap) {
    (void)ctx; (void)dst;
    struct sys_stat st;
    if (sys_stat(src, &st) == 0 && st.is_dir) return UFILEOP_OVERWRITE;
    if (g_asked++) return UFILEOP_OVERWRITE;
    snprintf(newname, (size_t)cap, "a (1)");
    return UFILEOP_RENAME;
}

// A file with two names, `a` and `z`, whose copy Keep both puts at `a (1)`
// -- where the tree's own `a (1)` then replaces it. `z` must not become a
// name of THAT.
static void links_after_replace(void) {
    sys_mkdir(DIR "/ls");
    sys_mkdir(DIR "/ld");
    sys_mkdir(DIR "/ld/ls");
    make(DIR "/ls/a", "mine");
    make(DIR "/ls/a (1)", "other");
    int linked = link(DIR "/ls/a", DIR "/ls/z");
    make(DIR "/ld/ls/a", "there");
    struct ufileop_policy p = { .on_conflict = both_then_replace, .keep = UFILEOP_KEEP_ALL };
    int r = ufileop_copy(DIR "/ls", DIR "/ld", &g_s, &p);
    utest_checkf(linked == 0 && r == UFILEOP_OK && g_asked == 2 && holds(DIR "/ld/ls/a (1)", "other") &&
                 holds(DIR "/ld/ls/z", "mine"), "a second name is not linked to a copy since replaced (r=%d, asked %d)", r, g_asked);
}

// A FOLDER IS NOT COPIED OR MOVED INTO ITSELF, however the two are spelled:
// the spellings alone were compared, and `cd a; cp -r . x` never ended
// (2026-12-30). The policy ends one that starts, or a failure would fill
// the disk.
static int one_step(void *ctx, const char *path, uint64_t done, uint64_t total) {
    (void)path; (void)done; (void)total;
    return ++*(int *)ctx < 20;
}

static void into_itself(void) {
    static const char *const how[][2] = {
        { ".", "x" }, { ".", "k/x" }, { "../self", "x" }, { DIR "/self", "x" }, { "../self", "k/../x" },
        { "../self", DIR "/self/k/x" }, { "../../ufo-test/self", "../self/x" },
    };
    char was[256];
    sys_mkdir(DIR "/self");
    sys_mkdir(DIR "/self/k");
    sys_mkdir(DIR "/selfie");
    make(DIR "/self/f", "one");
    if (!getcwd(was, sizeof was) || chdir(DIR "/self") != 0) { utest_check(0, "into the folder"); return; }
    for (unsigned i = 0; i < sizeof how / sizeof how[0]; i++) {
        int steps = 0;
        struct ufileop_policy p = { .on_progress = one_step, .ctx = &steps };
        int r = ufileop_copy(how[i][0], how[i][1], &g_s, &p);
        utest_checkf(r == UFILEOP_FAILED && !steps && !exists("x") && !exists("k/x"),
                     "in the folder, `cp -r %s %s` copies nothing (r=%d, %d steps)", how[i][0], how[i][1], r, steps);
        ufileop_remove("x", 1, &g_s, 0);
        ufileop_remove("k/x", 1, &g_s, 0);
        r = ufileop_move(how[i][0], how[i][1], &g_s, &p);
        utest_checkf(r == UFILEOP_FAILED && holds(DIR "/self/f", "one"), "...and `mv` moves nothing (r=%d)", r);
    }
    // What is NOT inside: a folder whose name only starts the same, and a
    // way out through the folder itself.
    utest_check(ufileop_copy(DIR "/self", "k/../../selfie/c", &g_s, 0) == UFILEOP_OK && holds(DIR "/selfie/c/f", "one"),
                "a neighbour named alike takes the copy, by a path through the folder");
    utest_check(ufileop_same("f", "../self/f") && !ufileop_same("f", DIR "/selfie/c/f"),
                "one file by two paths is the same, its copy is not");
    int linked = link("f", "f2");
    utest_check(linked == 0 && !ufileop_same("f", "f2"), "two hard links are two names");
    chdir(was);

    struct stat here, up;
    int fd = open(DIR "/self/f", O_RDONLY);
    struct stat byfd = { 0 };
    int ok = stat(DIR "/self/f", &here) == 0 && stat(DIR, &up) == 0 && fstat(fd, &byfd) == 0;
    close(fd);
    utest_checkf(ok && here.st_dev && here.st_dev == up.st_dev && byfd.st_dev == here.st_dev,
                 "st_dev is one number on one disk, by path and by descriptor (%llu, %llu, %llu)", (unsigned long long)up.st_dev,
                 (unsigned long long)here.st_dev, (unsigned long long)byfd.st_dev);
}

int main(void) {
    utest_begin("ufileop_test", "tree walks past 64 folders, move-with-replace, name checks",
                UTEST_VERDICT_FILE);
    ufileop_remove(DIR, 1, &g_s, 0);
    sys_mkdir(DIR);
    sys_mkdir(DIR "/src");
    for (int i = 0; i < DIRS; i++) {
        char p[96];
        snprintf(p, sizeof p, DIR "/src/d%03d", i);
        sys_mkdir(p);
        snprintf(p, sizeof p, DIR "/src/d%03d/f.txt", i);
        make(p, "x");
    }

    int r = ufileop_copy(DIR "/src", DIR "/dst", &g_s, 0);
    int n = count_files(DIR "/dst");
    utest_checkf(r == UFILEOP_OK && n == DIRS, "a tree of %d folders copies whole (r=%d, %d files)",
                 DIRS, r, n);
    r = ufileop_remove(DIR "/dst", 1, &g_s, 0);
    utest_checkf(r == UFILEOP_OK && !exists(DIR "/dst"), "...and removes whole (r=%d)", r);

    // REPLACE ON A MOVE: the old file is set aside, not deleted first,
    // and nothing of it is left once the move has landed.
    make(DIR "/a.txt", "new");
    make(DIR "/b.txt", "old");
    struct ufileop_policy replace = { 0 };   // no on_conflict: OVERWRITE
    r = ufileop_move(DIR "/a.txt", DIR "/b.txt", &g_s, &replace);
    utest_checkf(r == UFILEOP_OK && holds(DIR "/b.txt", "new") && !exists(DIR "/a.txt"),
                 "a move onto a file replaces it (r=%d)", r);
    utest_check(!exists(DIR "/.b.txt.replaced"), "...and leaves no set-aside copy behind");

    // A REPLACE THAT IS CANCELLED keeps the old file: the copy wrote into
    // a set-aside, not over it.
    make(DIR "/c.txt", "new");
    make(DIR "/b.txt", "old");
    struct ufileop_policy stop = { .on_progress = cancel_now };
    r = ufileop_copy(DIR "/c.txt", DIR "/b.txt", &g_s, &stop);
    utest_checkf(r == UFILEOP_CANCELLED && holds(DIR "/b.txt", "old"),
                 "a cancelled replace keeps the old file's bytes (r=%d)", r);
    utest_check(!exists(DIR "/.b.txt.replaced"), "...and leaves no set-aside copy");

    // The same by a bare name, as `cp c.txt b.txt` gives it: the set-aside is
    // beside the file, not in the root folder, where only root on that very
    // disk could have put it.
    char was[256];
    if (getcwd(was, sizeof was) && chdir(DIR) == 0) {
        struct ufileop_policy look = { .on_progress = look_beside };
        r = ufileop_copy("c.txt", "b.txt", &g_s, &look);
        utest_checkf(r == UFILEOP_CANCELLED && holds("b.txt", "old") && g_beside && !exists(".b.txt.replaced"),
                     "...and one named without its folder is set aside beside it (r=%d, beside %d)", r, g_beside);
        chdir(was);
    }

    // A MERGE-MOVE KEEPS WHAT WAS SKIPPED: a folder moved onto one of its
    // name merges, and a file skipped at its conflict stays in the source
    // (it used to be deleted with the rest of the source tree).
    sys_mkdir(DIR "/ms");
    sys_mkdir(DIR "/md");
    sys_mkdir(DIR "/md/ms");
    make(DIR "/ms/keep.txt", "src");
    make(DIR "/ms/go.txt", "go");
    make(DIR "/md/ms/keep.txt", "dst");
    struct ufileop_policy skip = { .on_conflict = skip_files };
    r = ufileop_move(DIR "/ms", DIR "/md", &g_s, &skip);
    utest_checkf(holds(DIR "/ms/keep.txt", "src") && holds(DIR "/md/ms/keep.txt", "dst"),
                 "a skipped file stays in the source, the target's untouched (r=%d)", r);
    utest_checkf(holds(DIR "/md/ms/go.txt", "go") && !exists(DIR "/ms/go.txt"),
                 "...and the file with no conflict moved (r=%d)", r);

    // A move of a FOLDER tree onto a new name (rename, same parent).
    r = ufileop_move(DIR "/src", DIR "/moved", &g_s, 0);
    n = count_files(DIR "/moved");
    utest_checkf(r == UFILEOP_OK && n == DIRS && !exists(DIR "/src"),
                 "a tree of %d folders moves whole (r=%d, %d files)", DIRS, r, n);

    links_after_replace();
    into_itself();

    FILE *one = fopen(DIR "/settle.txt", "w");
    if (one) { fputs("x", one); fclose(one); }
    r = ufileop_copy(DIR "/settle.txt", DIR "/settled.txt", &g_s, 0);
    utest_checkf(r == UFILEOP_OK && g_s.last && ufileop_settle(&g_s) == 0 && !g_s.last &&
                 ufileop_settle(&g_s) == 0, "a copy is settled once, and nothing is left to settle");

    static const struct { const char *name; int ok; } names[] = {
        { "a.txt", 1 }, { ".hidden", 1 }, { "a..b", 1 }, { "", 0 }, { ".", 0 },
        { "..", 0 }, { "../x", 0 }, { "sub/x", 0 }, { "x/", 0 },
    };
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++)
        utest_checkf(ufileop_name_ok(names[i].name) == names[i].ok, "name_ok(\"%s\") is %d",
                     names[i].name, names[i].ok);

    static const struct { const char *name; int ok; } members[] = {
        { "a/b.txt", 1 }, { "dir/", 1 }, { "a..b/c", 1 }, { "..x", 1 }, { "../evil", 0 },
        { "a/../../evil", 0 }, { "/etc/passwd", 0 }, { "a/..", 0 }, { "..", 0 },
    };
    for (unsigned i = 0; i < sizeof members / sizeof members[0]; i++)
        utest_checkf(uarchive_name_safe(members[i].name) == members[i].ok,
                     "uarchive_name_safe(\"%s\") is %d", members[i].name, members[i].ok);

    static const struct { const char *name, *query; int has; } finds[] = {
        { "Apple.txt", "ppl", 1 }, { "Apple.txt", "APPLE", 1 }, { "apple", "apx", 0 },
        { "x", "", 1 }, { "", "a", 0 },
        { "\xc3\xa4rzte.txt", "\xc3\x84", 1 },                 // "ärzte" finds "Ä"
        { "\xc3\x84RZTE", "\xc3\xa4rz", 1 },                   // ...and the other way
        { "caf\xc3\xa9", "CAF\xc3\x89", 1 },                   // é / É
        { "\xc5\x81\xc3\xb3" "d\xc5\xba", "\xc5\x82\xc3\x93" "D\xc5\xb9", 1 },   // Łódź / łÓDŹ
        { "\xce\x91\xce\xb8\xce\xae\xce\xbd\xce\xb1", "\xce\xb1\xce\x98", 1 },  // Greek
        { "\xd0\x9c\xd0\xbe\xd1\x81\xd0\xba\xd0\xb2\xd0\xb0", "\xd0\xbc\xd0\x9e", 1 },  // Cyrillic
        { "\xc3\xa4", "a", 0 },                                // a diaeresis is not folded away
    };
    for (unsigned i = 0; i < sizeof finds / sizeof finds[0]; i++)
        utest_checkf(ufind_name_has(finds[i].name, finds[i].query) == finds[i].has,
                     "ufind_name_has #%u is %d", i, finds[i].has);

    ufileop_remove(DIR, 1, &g_s, 0);
    return utest_end();
}
