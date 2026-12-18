// The pipeline core -- sort, uniq, cut, tr, tee, seq, basename, dirname,
// rmdir, which, date, find, du and xargs -- run as children with their
// output on pipes, against answers GNU's tools give for the same input.
//
// The host build of each tool was compared with GNU's while writing
// them; what this adds is what only the machine has: the directory walk
// (and its post-order visit, find -delete and du), the shell's program
// lookup, the clock's zone, libc's floating printf, and spawning --
// find -exec, xargs, a command's stdin on /dev/null.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "rt/sys.h"
#include "base/utest.h"

static char g_dir[96];
static char g_out[16384];

static int run(char *const *argv, const char *in) {
    char path[32];
    snprintf(path, sizeof path, "/bin/%s", argv[0]);
    int out[2], inp[2] = { -1, -1 };
    if (pipe(out) != 0) return -1000;
    if (in && pipe(inp) != 0) return -1000;
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.stdout_fd = out[1];
    if (in) o.stdin_fd = inp[0];
    int pid = sys_spawn_opts(path, &o);
    close(out[1]);
    if (in) {
        close(inp[0]);
        if (pid > 0) write(inp[1], in, strlen(in));
        close(inp[1]);
    }
    size_t n = 0;
    for (;;) {
        ssize_t r = read(out[0], g_out + n, sizeof g_out - 1 - n);
        if (r <= 0) break;
        n += (size_t)r;
    }
    g_out[n] = '\0';
    close(out[0]);
    if (pid <= 0) return -1000;
    int code = -1;
    sys_waitpid(pid, &code);
    return code;
}

static void expect(char *const *argv, const char *in, int code, const char *want, const char *what) {
    int got = run(argv, in);
    if (got == code && !strcmp(g_out, want)) { utest_check(1, what); return; }
    char detail[300];
    snprintf(detail, sizeof detail, "exit %d (want %d), output \"%.200s\"", got, code, g_out);
    utest_check_detail(0, what, detail);
}

// The same, with the output sorted by /bin/sort first: a walk's order is
// the directory's, which is not this test's business.
static void expect_sorted(char *const *argv, const char *want, const char *what) {
    int got = run(argv, 0);
    char *copy = strdup(g_out);
    char *const sort[] = { "sort", 0 };
    if (got == 0 && copy) run(sort, copy);
    free(copy);
    if (got == 0 && !strcmp(g_out, want)) { utest_check(1, what); return; }
    char detail[300];
    snprintf(detail, sizeof detail, "exit %d, sorted output \"%.200s\"", got, g_out);
    utest_check_detail(0, what, detail);
}

#define A(...) ((char *const[]){ __VA_ARGS__, 0 })

static char *at(const char *rel) {
    static char bufs[8][160];
    static int k;
    char *b = bufs[k++ & 7];
    snprintf(b, sizeof bufs[0], "%s%s%s", g_dir, *rel ? "/" : "", rel);
    return b;
}

static void put(const char *rel, size_t n) {
    FILE *f = fopen(at(rel), "w");
    for (size_t i = 0; f && i < n; i++) fputc('x', f);
    if (f) fclose(f);
}

static void filters(void) {
    expect(A("sort"), "pear\napple\nBanana\n", 0, "Banana\napple\npear\n", "sort: byte order");
    expect(A("sort", "-f", "-r"), "b\nA\nc\n", 0, "c\nb\nA\n", "sort -f -r");
    expect(A("sort", "-n"), "10\n9\n-3\n2.5\n", 0, "-3\n2.5\n9\n10\n", "sort -n");
    expect(A("sort", "-h"), "2K\n1M\n512\n", 0, "512\n2K\n1M\n", "sort -h");
    expect(A("sort", "-t", ":", "-k2,2n", "-k1,1r"), "a:2\nb:1\nc:2\n", 0, "b:1\nc:2\na:2\n",
           "sort -k given twice: both keys, in order");
    expect(A("sort", "-u"), "b\na\nb\n", 0, "a\nb\n", "sort -u");
    expect(A("sort", "-c"), "a\nc\nb\n", 1, "", "sort -c finds disorder");
    expect(A("sort", "-k", "x"), "a\n", 2, "", "sort -k with a bad key is a usage error");

    expect(A("uniq", "-c"), "a\na\nb\n", 0, "      2 a\n      1 b\n", "uniq -c");
    expect(A("uniq", "-d"), "a\na\nb\n", 0, "a\n", "uniq -d");

    expect(A("cut", "-d", ":", "-f", "1,3"), "a:b:c\nnone\n", 0, "a:c\nnone\n", "cut -d: -f1,3");
    expect(A("cut", "-c", "1-3"), "\xc3\xa4iti\n", 0, "\xc3\xa4it\n", "cut -c counts UTF-8 characters");
    expect(A("cut", "-d", ":", "--complement", "-f", "2"), "a:b:c\n", 0, "a:c\n", "cut --complement");

    expect(A("tr", "a-z", "A-Z"), "hello\n", 0, "HELLO\n", "tr a-z A-Z");
    expect(A("tr", "[:lower:]", "[:upper:]"), "\xc3\xa4iti \xc5\xa1" "akki\n", 0, "\xc3\x84ITI \xc5\xa0" "AKKI\n",
           "tr [:lower:] [:upper:] capitalises a and s with diacritics");
    expect(A("tr", "-s", " "), "a   b\n", 0, "a b\n", "tr -s");
    expect(A("tr", "-cd", "0-9"), "a1b2\n", 0, "12", "tr -cd");

    char *log = at("tee.log");
    expect(A("tee", log), "one\n", 0, "one\n", "tee: standard output");
    expect(A("tee", "-a", log), "two\n", 0, "two\n", "tee -a");
    expect(A("cat", log), 0, 0, "one\ntwo\n", "tee wrote, then -a added to, the file");

    expect(A("seq", "3"), 0, 0, "1\n2\n3\n", "seq 3");
    expect(A("seq", "-s", ",", "-w", "8", "10"), 0, 0, "08,09,10\n", "seq -s, -w");
    expect(A("seq", "0", ".25", "1"), 0, 0, "0.00\n0.25\n0.50\n0.75\n1.00\n", "seq with a fraction: libc's printf");
    expect(A("seq", "-5", "-2", "-9"), 0, 0, "-5\n-7\n-9\n", "seq: negative numbers are operands");
}

static void paths(void) {
    expect(A("basename", "/usr/share/doc/top.md", ".md"), 0, 0, "top\n", "basename with a suffix");
    expect(A("basename", "-a", "/a/b/", "/"), 0, 0, "b\n/\n", "basename -a: trailing slash, root");
    expect(A("dirname", "/usr/share/doc/", "top.md"), 0, 0, "/usr/share\n.\n", "dirname");

    mkdir(at("r"), 0755);
    mkdir(at("r/a"), 0755);
    mkdir(at("r/a/b"), 0755);
    expect(A("rmdir", "-p", at("r/a/b")), 0, 1, "", "rmdir -p stops at the first it cannot remove (the test folder)");
    struct stat st;
    utest_checkf(stat(at("r"), &st) != 0, "rmdir -p removed r/a/b, r/a and r");

    expect(A("which", "ls"), 0, 0, "/bin/ls\n", "which ls: the shell's lookup");
    expect(A("which", "-s", "no-such-command"), 0, 1, "", "which: not found is exit 1");

    expect(A("date", "-u", "-d", "@0", "+%F %T %s"), 0, 0, "1970-01-01 00:00:00 0\n", "date -d @0");
    expect(A("date", "-u", "-d", "2026-12-28", "+%A %V %G %j"), 0, 0, "Monday 53 2026 362\n",
           "date: ISO week 53 of 2026");
    expect(A("date", "-u", "-d", "2027-01-01T12:00+02:00", "-Iseconds"), 0, 0, "2027-01-01T10:00:00+00:00\n",
           "date -Iseconds of a time with an offset");
    expect(A("date", "-d", "nonsense"), 0, 1, "", "date refuses a date it cannot read");
}

static void trees(void) {
    mkdir(at("t"), 0755);
    mkdir(at("t/a"), 0755);
    mkdir(at("t/a/b"), 0755);
    mkdir(at("t/e"), 0755);
    put("t/x.c", 3);
    put("t/a/y.c", 100);
    put("t/a/b/z.h", 2000);
    put("t/a/b/sp ace.c", 0);
    static char want[1024];
    char *t = at("t");

    snprintf(want, sizeof want, "%s/a/b/sp ace.c\n%s/a/y.c\n%s/x.c\n", t, t, t);
    expect_sorted(A("find", t, "-name", "*.c"), want, "find -name");
    snprintf(want, sizeof want, "%s\n%s/a\n%s/a/b\n%s/e\n", t, t, t, t);
    expect_sorted(A("find", t, "-type", "d"), want, "find -type d, the start folder included");
    snprintf(want, sizeof want, "%s/a\n%s/e\n%s/x.c\n", t, t, t);
    expect_sorted(A("find", t, "-mindepth", "1", "-maxdepth", "1"), want, "find -mindepth 1 -maxdepth 1");
    snprintf(want, sizeof want, "%s/a/b/sp ace.c\n%s/e\n", t, t);
    expect_sorted(A("find", t, "-empty"), want, "find -empty: a file and a folder");
    snprintf(want, sizeof want, "%s/a/b/z.h\n%s/a/y.c\n", t, t);
    expect_sorted(A("find", t, "-name", "*.h", "-o", "-size", "+0", "-name", "y*"), want, "find with -o");
    snprintf(want, sizeof want, "%s/a/b\n", t);
    expect_sorted(A("find", t, "-name", "b", "-prune", "-print", "-o", "-name", "*.h", "-print"),
                  want, "find -prune keeps find out of a folder");
    expect_sorted(A("find", t, "-name", "*.c", "-exec", "basename", "{}", ";"), "sp ace.c\nx.c\ny.c\n",
                  "find -exec ... ; runs once per file");
    {
        int code = run(A("find", t, "-name", "*.c", "-exec", "echo", "{}", "+"), 0);
        int n = 0;
        for (char *p = g_out; *p; p++) n += *p == '\n';
        utest_checkf(code == 0 && n == 1, "find -exec ... + runs once for all three (%d lines)", n);
    }

    // -depth: a folder after its contents -- the walk's post-order visit.
    run(A("find", t, "-depth"), 0);
    char *in = strstr(g_out, "/a/b/z.h\n"), *dir = strstr(g_out, "/a/b\n");
    utest_checkf(in && dir && in < dir, "find -depth lists a/b after a/b/z.h");

    snprintf(want, sizeof want, "2103\t%s\n", t);
    expect(A("du", "-s", "-b", t), 0, 0, want, "du -s -b: every file's length added up");
    int code = run(A("du", t), 0);
    char *copy = strdup(g_out);
    if (copy) run(A("sort", "-k2"), copy);
    free(copy);
    snprintf(want, sizeof want, "3\t%s\n3\t%s/a\n2\t%s/a/b\n0\t%s/e\n", t, t, t, t);
    utest_check_detail(code == 0 && !strcmp(g_out, want), "du: KiB rounded up, a folder's total its own", g_out);

    // find -print0 | xargs -0, with a space in a name.
    run(A("find", t, "-name", "sp*", "-print0"), 0);
    static char print0[256];
    memcpy(print0, g_out, sizeof print0);
    int pid_ok = 1;
    {
        int out[2], inp[2];
        pipe(out);
        pipe(inp);
        struct sys_spawn_opts o;
        sys_spawn_opts_init(&o);
        char *const argv[] = { "xargs", "-0", "basename", 0 };
        o.argv = argv;
        o.stdout_fd = out[1];
        o.stdin_fd = inp[0];
        int pid = sys_spawn_opts("/bin/xargs", &o);
        close(out[1]);
        close(inp[0]);
        size_t len = strlen(print0) + 1;   // the NUL ends the one item
        if (pid > 0) write(inp[1], print0, len);
        close(inp[1]);
        ssize_t r = read(out[0], g_out, sizeof g_out - 1);
        g_out[r > 0 ? r : 0] = 0;
        close(out[0]);
        int st = -1;
        if (pid > 0) sys_waitpid(pid, &st);
        pid_ok = pid > 0 && st == 0;
    }
    utest_check_detail(pid_ok && !strcmp(g_out, "sp ace.c\n"), "find -print0 | xargs -0 keeps a space in a name", g_out);

    expect(A("xargs", "-n", "2", "echo"), "a b c\n", 0, "a b\nc\n", "xargs -n 2");
    expect(A("xargs", "-I", "%", "echo", "[%]"), "one\ntwo\n", 0, "[one]\n[two]\n", "xargs -I");
    expect(A("xargs", "cat"), "", 0, "", "xargs: the command's stdin is /dev/null, not xargs' own");
    expect(A("xargs", "false"), "x\n", 123, "", "xargs: a failed command is exit 123");
    expect(A("xargs", "no-such-command"), "x\n", 127, "", "xargs: a missing command is exit 127");

    // find -delete empties and removes the tree, contents first.
    expect(A("find", t, "-delete"), 0, 0, "", "find -delete");
    struct stat st;
    utest_checkf(stat(t, &st) != 0, "find -delete removed the folder itself, after its contents");
}

int main(void) {
    utest_begin("pipecore_test", "sort uniq cut tr tee seq basename dirname rmdir which date find du xargs",
                UTEST_VERDICT_FILE);
    if (!tmppath(g_dir, sizeof g_dir, TMP_VOLATILE, "pipecore")) {
        utest_check(0, "a scratch path");
        return utest_end();
    }
    mkdir(g_dir, 0755);
    filters();
    paths();
    trees();
    unlink(at("tee.log"));
    rmdir(g_dir);
    return utest_end();
}
