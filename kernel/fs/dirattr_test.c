// The directory-attribute cache (kernel/dirattr.h). What a broken cache
// would still pass, and what stops it: a cache that never hit passes
// every "it changed" check, so each one first proves the entry HIT; one
// keyed by hash alone passes a single-path test, so hundreds of unput
// paths -- some sharing the put one's slot -- must miss; and each way a
// folder changes (chmod, chown, delete, rename) has a case that answers
// the OLD mode if its forget is removed from vfs.c.
#include "ktest.h"
#include "kapi.h"
#include "dirattr.h"
#include "kfmt.h"

static struct fs_stat_info dir_of(uint16_t mode, uint32_t uid) {
    struct fs_stat_info st;
    k_memset(&st, 0, sizeof st);
    st.is_dir = 1;
    st.mode = mode;
    st.uid = uid;
    st.gid = uid + 1;
    return st;
}

static void put(const char *path, const struct fs_stat_info *st) {
    struct dirattr_stamp s;
    dirattr_stamp(path, &s);
    dirattr_put(path, st, &s);
}

static uint64_t hits(void) {
    struct dirattr_counts c;
    dirattr_counts(&c);
    return c.hits;
}

KTEST("dirattr", "a folder put is got back; a file is never kept") {
    struct fs_stat_info st = dir_of(0750, 1000), got;
    put("/.kt_da/folder", &st);
    KTEST_ASSERT(dirattr_get("/.kt_da/folder", &got));
    KTEST_ASSERT_EQ(got.mode, 0750);
    KTEST_ASSERT_EQ(got.uid, 1000);
    KTEST_ASSERT_EQ(got.gid, 1001);
    KTEST_ASSERT_EQ(got.is_dir, 1);
    st.is_dir = 0;
    put("/.kt_da/file", &st);
    KTEST_ASSERT_EQ(dirattr_get("/.kt_da/file", &got), 0);
}

KTEST("dirattr", "forget_all and forget make an entry miss") {
    struct fs_stat_info st = dir_of(0700, 0), got;
    put("/.kt_da/a", &st);
    KTEST_ASSERT(dirattr_get("/.kt_da/a", &got));
    dirattr_forget_all();
    KTEST_ASSERT_EQ(dirattr_get("/.kt_da/a", &got), 0);
    put("/.kt_da/a", &st);
    KTEST_ASSERT(dirattr_get("/.kt_da/a", &got));
    dirattr_forget("/.kt_da/a");
    KTEST_ASSERT_EQ(dirattr_get("/.kt_da/a", &got), 0);
}

KTEST("dirattr", "a fill stamped before a forget is stale on arrival") {
    struct fs_stat_info st = dir_of(0700, 0), got;
    struct dirattr_stamp s;
    dirattr_stamp("/.kt_da/late", &s);
    dirattr_forget("/.kt_da/late");      // lands while the fill "waits on the disk"
    dirattr_put("/.kt_da/late", &st, &s);
    KTEST_ASSERT_EQ(dirattr_get("/.kt_da/late", &got), 0);
    dirattr_stamp("/.kt_da/late", &s);
    dirattr_forget_all();
    dirattr_put("/.kt_da/late", &st, &s);
    KTEST_ASSERT_EQ(dirattr_get("/.kt_da/late", &got), 0);
}

KTEST("dirattr", "a path never put misses, even one sharing the slot") {
    struct fs_stat_info st = dir_of(0777, 0), got;
    put("/.kt_da/open", &st);
    char path[48];
    int hit = 0;
    for (int i = 0; i < 2000; i++) {
        k_snprintf(path, sizeof path, "/.kt_da/other%d", i);
        hit += dirattr_get(path, &got);
    }
    KTEST_ASSERT_EQ(hit, 0);
    KTEST_ASSERT(dirattr_get("/.kt_da/open", &got));
}

KTEST("dirattr", "a path too long to keep inline is never cached") {
    static char path[400];
    path[0] = '/';
    for (int i = 1; i < 300; i++) path[i] = 'x';
    path[300] = '\0';
    struct fs_stat_info st = dir_of(0755, 0), got;
    struct dirattr_counts before, after;
    dirattr_counts(&before);
    put(path, &st);
    dirattr_counts(&after);
    KTEST_ASSERT_EQ(dirattr_get(path, &got), 0);
    KTEST_ASSERT_EQ(after.too_long, before.too_long + 1);
}

// The same answer as the backend, from the cache: a hit, and the mode
// the last change left.
static int answers(const char *path, uint16_t mode) {
    struct fs_stat_info a, b;
    if (!fs_perm_attrs(path, &a)) return 0;   // the fill
    uint64_t h = hits();
    if (!fs_perm_attrs(path, &b) || hits() != h + 1) return 0;   // ...and a hit
    return a.mode == mode && b.mode == mode;
}

#define D  "/.kt_dirattr"
#define D2 "/.kt_dirattr2"

static void clean(void) {
    fs_delete(D "/sub");
    fs_delete(D);
    fs_delete(D2 "/sub");
    fs_delete(D2);
}

KTEST("dirattr", "chmod, chown, delete and rename change what fs_perm_attrs answers") {
    clean();
    if (!fs_mkdir(D)) KTEST_SKIP("the root takes no folder");
    KTEST_ASSERT_EQ(fs_chmod(D, 0700), 0);
    KTEST_ASSERT(answers(D, 0700));

    KTEST_ASSERT_EQ(fs_chmod(D, 0750), 0);
    KTEST_ASSERT(answers(D, 0750));

    struct fs_stat_info st;
    if (fs_chown(D, 1000, 1000) == 0) {
        KTEST_ASSERT(fs_perm_attrs(D, &st) && st.uid == 1000);
    }

    // Deleted and made again with no chmod: only the delete's forget can
    // tell the cache.
    KTEST_ASSERT(fs_delete(D));
    KTEST_ASSERT(fs_mkdir(D));
    KTEST_ASSERT(fs_attrs(D, &st));
    uint16_t fresh = st.mode;
    KTEST_ASSERT(fresh != 0750);   // precondition: the old mode would be told apart
    KTEST_ASSERT(answers(D, fresh));

    // A folder BELOW a renamed one, its path made again: only the
    // rename's forget can tell the cache.
    KTEST_ASSERT(fs_mkdir(D "/sub"));
    KTEST_ASSERT_EQ(fs_chmod(D "/sub", 0700), 0);
    KTEST_ASSERT(answers(D "/sub", 0700));
    if (fs_rename(D, D2)) {
        KTEST_ASSERT(fs_mkdir(D));
        KTEST_ASSERT(fs_mkdir(D "/sub"));
        KTEST_ASSERT(fs_attrs(D "/sub", &st) && st.mode != 0700);
        KTEST_ASSERT(answers(D "/sub", st.mode));
    }
    clean();
}
