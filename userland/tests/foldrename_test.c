// foldrename_test [DIR [all]] -- rename() where names fold case: FAT and exFAT.
//
// A folder renamed to its own name in another case "already exists" there,
// and rename() cleared the empty folder in the way -- the one it was asked
// to rename (2026-12-30). DIR is a folder on such a volume;
// tools/tests/sweep/fat32_test.py and tools/hostchecks/exfat_hostcheck.py
// give it one; "all" where letters beyond A-Z fold too, which FAT32's driver
// does not do. With none it uses /tmp, where `Foo` and `foo` are two names
// and the empty one IS replaced.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "rt/sys.h"
#include "base/utest.h"
#include "base/ufileop.h"

static char g_dir[128];

static const char *at(const char *name) {
    static char buf[2][256];
    static int i;
    i ^= 1;
    snprintf(buf[i], sizeof buf[i], "%s/%s", g_dir, name);
    return buf[i];
}

// How many entries are spelled exactly `name`.
static int listed(const char *name) {
    int n = 0;
    DIR *d = opendir(g_dir);
    for (struct dirent *e; d && (e = readdir(d));) n += !strcmp(e->d_name, name);
    if (d) closedir(d);
    return n;
}

static int put(const char *name, const char *text) {
    int fd = open(at(name), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 0;
    int ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
    return close(fd) == 0 && ok;
}

static int holds(const char *name, const char *text) {
    char got[64] = { 0 };
    int fd = open(at(name), O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, got, sizeof got - 1);
    close(fd);
    return n == (ssize_t)strlen(text) && !strcmp(got, text);
}

int main(int argc, char **argv) {
    utest_begin("foldrename_test", "rename() to the same name in another case", UTEST_VERDICT_FILE);
    snprintf(g_dir, sizeof g_dir, "%s/foldrename", argc > 1 ? argv[1] : "/tmp");
    utest_checkf(mkdir(g_dir, 0755) == 0, "a scratch folder: %s", g_dir);
    struct stat st;
    mkdir(at("Foo"), 0755);
    int folds = stat(at("foo"), &st) == 0;
    utest_checkf(argc < 2 || folds, "names fold case there");

    errno = 0;
    int rc = rename(at("Foo"), at("foo"));
    utest_checkf(rc == 0, "an empty folder takes its name in another case (errno %d)", errno);
    utest_checkf(listed("foo") == 1 && listed("Foo") == 0, "...and is there, spelled so");

    put("foo/leaf", "leaf");
    rc = rename(at("foo"), at("FOO"));
    utest_checkf(rc == 0 && listed("FOO") == 1 && holds("FOO/leaf", "leaf"), "a full one too, with what is in it");

    put("Note.txt", "one");
    rc = rename(at("Note.txt"), at("note.TXT"));
    utest_checkf(rc == 0 && listed("note.TXT") == 1 && holds("note.TXT", "one"), "a file too");
    // What `mv` and the File Manager call: it refuses a name that is TAKEN,
    // and a file's own name is not.
    rc = sys_rename(at("note.TXT"), at("NOTE.txt"));
    utest_checkf(rc == 0 && listed("NOTE.txt") == 1 && holds("NOTE.txt", "one"), "sys_rename() does it as well");
    put("other", "two");
    rc = sys_rename(at("other"), at("NOTE.txt"));
    utest_checkf(rc != 0 && holds("NOTE.txt", "one") && holds("other", "two"), "...and still refuses another file's name");

    rc = rename(at("other"), at("NOTE.txt"));
    utest_checkf(rc == 0 && holds("NOTE.txt", "two") && !listed("other"), "rename() replaces that file");
    mkdir(at("empty"), 0755);
    rc = rename(at("FOO"), at("empty"));
    utest_checkf(rc == 0 && holds("empty/leaf", "leaf") && !listed("FOO"), "a folder still replaces another, empty one");
    rc = rename(at("empty"), at(folds ? "EMPTY/in" : "empty/in"));
    utest_checkf(rc != 0 && holds("empty/leaf", "leaf"), "a folder is not moved into itself");

    utest_checkf(rc != 0 && errno == EINVAL, "...and hears EINVAL, not an error `mv` copies for (errno %d)", errno);
    if (folds) {
        static struct ufileop s;   // 64 KiB
        rc = ufileop_move(at("empty"), at("Empty"), &s, 0);
        utest_checkf(rc == UFILEOP_OK && listed("Empty") == 1 && holds("empty/leaf", "leaf"),
                     "`mv empty Empty` changes the folder's case");
        rc = ufileop_move(at("empty"), at("EMPTY/in"), &s, 0);
        utest_checkf(rc != UFILEOP_OK && holds("empty/leaf", "leaf"), "`mv empty EMPTY/in` moves nothing");
        rc = ufileop_copy(at("empty"), at("EMPTY/in"), &s, 0);
        utest_checkf(rc != UFILEOP_OK && stat(at("empty/in"), &st) != 0, "`cp -r empty EMPTY/in` copies nothing");
        rc = ufileop_copy(at("NOTE.txt"), at("note.txt"), &s, 0);
        utest_checkf(rc != UFILEOP_OK && holds("NOTE.txt", "two"), "`cp NOTE.txt note.txt` leaves the file");

        // Two EMPTY files have no cluster to tell them apart by.
        put("nil", "");
        put("void", "");
        utest_check(ufileop_same(at("nil"), at("NIL")), "an empty file is itself in another case");
        utest_check(!ufileop_same(at("nil"), at("void")), "...and not another empty file");
        rc = ufileop_copy(at("void"), at("nil"), &s, 0);
        utest_checkf(rc == UFILEOP_OK, "...so one replaces the other (r=%d)", rc);
        unlink(at("void"));
        unlink(at("nil"));
    }
    if (argc > 2) {
        static struct ufileop s;
        mkdir(at("\xc3\xa4iti"), 0755);   // "äiti", "ÄITI"
        put("\xc3\xa4iti/leaf", "leaf");
        utest_checkf(stat(at("\xc3\x84ITI"), &st) == 0, "a letter beyond A-Z folds there");
        rc = ufileop_copy(at("\xc3\xa4iti"), at("\xc3\x84ITI/in"), &s, 0);
        utest_checkf(rc != UFILEOP_OK && stat(at("\xc3\xa4iti/in"), &st) != 0, "`cp -r \xc3\xa4iti \xc3\x84ITI/in` copies nothing");
        rc = ufileop_move(at("\xc3\xa4iti"), at("\xc3\x84iti"), &s, 0);
        utest_checkf(rc == UFILEOP_OK && listed("\xc3\x84iti") == 1 && holds("\xc3\xa4iti/leaf", "leaf"),
                     "`mv \xc3\xa4iti \xc3\x84iti` changes the folder's case");
        unlink(at("\xc3\xa4iti/leaf"));
        rmdir(at("\xc3\xa4iti"));
    }

    unlink(at("empty/leaf"));
    rmdir(at("empty"));
    unlink(at("NOTE.txt"));
    utest_checkf(rmdir(g_dir) == 0, "nothing is left behind");
    return utest_end();
}
