// /bin/grep run as a child, its output on a pipe, against what GNU grep
// 3.11 printed for the same fixture and input (with -E where SaunaOS's
// ERE default and GNU's BRE one differ).
//
// What only the machine has: the folder walk (-r, --include,
// --exclude-dir), a binary file, a line far past the old 1 KiB buffer,
// and the exit statuses a script branches on.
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
static char *g_long;   // 3000 x's then END

static int run(char *const *argv, const char *in) {
    int out[2], inp[2] = { -1, -1 };
    if (pipe(out) != 0) return -1000;
    if (in && pipe(inp) != 0) return -1000;
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.stdout_fd = out[1];
    if (in) o.stdin_fd = inp[0];
    int pid = sys_spawn_opts(strcmp(argv[0], "sort") ? "/bin/grep" : "/bin/sort", &o);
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

static void report(int ok, int got, int code, const char *what) {
    if (ok) { utest_check(1, what); return; }
    char detail[300];
    snprintf(detail, sizeof detail, "exit %d (want %d), output \"%.200s\"", got, code, g_out);
    utest_check_detail(0, what, detail);
}

static void expect(char *const *argv, const char *in, int code, const char *want, const char *what) {
    int got = run(argv, in);
    report(got == code && !strcmp(g_out, want), got, code, what);
}

// A walk's order is the folder's, not this test's business: sorted first.
static void expect_sorted(char *const *argv, int code, const char *want, const char *what) {
    int got = run(argv, 0);
    char *copy = strdup(g_out);
    char *const sort[] = { "sort", 0 };
    if (copy) run(sort, copy);
    free(copy);
    report(got == code && !strcmp(g_out, want), got, code, what);
}

#define A(...) ((char *const[]){ "grep", __VA_ARGS__, 0 })

static void put(const char *rel, const char *data, size_t n) {
    int fd = open(rel, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { write(fd, data, n); close(fd); }
}

static void fixture(void) {
    mkdir("d", 0755);
    mkdir("d/sub", 0755);
    mkdir("d/skip", 0755);
    put("a.txt", "foo\nxfoo foo-x\nFOO bar\nlast foo", 31);
    put("d/b.txt", "foo here\nnothing\n", 17);
    put("d/c.log", "foo log\n", 8);
    put("d/none.txt", "nothing\n", 8);
    put("d/sub/e.txt", "deep foo\n", 9);
    put("d/skip/x.txt", "foo skipped\n", 12);
    put("bin.dat", "abc\0foo\nfoo bar\n", 16);
}

static void cleanup(void) {
    static const char *files[] = { "a.txt", "d/b.txt", "d/c.log", "d/none.txt", "d/sub/e.txt",
                                   "d/skip/x.txt", "bin.dat" };
    for (unsigned i = 0; i < sizeof files / sizeof files[0]; i++) unlink(files[i]);
    rmdir("d/sub");
    rmdir("d/skip");
    rmdir("d");
}

static void matching(void) {
    expect(A("foo", "a.txt"), 0, 0, "foo\nxfoo foo-x\nlast foo\n", "lines that match, the last one with no newline");
    expect(A("-i", "foo", "a.txt"), 0, 0, "foo\nxfoo foo-x\nFOO bar\nlast foo\n", "-i");
    expect(A("-c", "foo", "a.txt"), 0, 0, "3\n", "-c");
    expect(A("-v", "foo", "a.txt"), 0, 0, "FOO bar\n", "-v");
    expect(A("-nw", "foo", "a.txt"), 0, 0, "1:foo\n2:xfoo foo-x\n4:last foo\n", "-n -w: foo-x is a word, xfoo is not");
    expect(A("-o", "foo", "a.txt"), 0, 0, "foo\nfoo\nfoo\nfoo\n", "-o: every match on its own line");
    expect(A("-onw", "f.o", "a.txt"), 0, 0, "1:foo\n2:foo\n4:foo\n", "-o -n -w");
    expect(A("-ow", "x[a-z ]*"), "x y_z\n", 0, "x\n", "-w takes a shorter match that ends at a word edge");
    expect(A("-ow", "@x"), "@x@x x@x\n", 0, "@x\n", "-w: a word character before the match refuses it");
    expect(A("fo+", "a.txt"), 0, 0, "foo\nxfoo foo-x\nlast foo\n", "ERE without -E");
    expect(A("-E", "fo+", "a.txt"), 0, 0, "foo\nxfoo foo-x\nlast foo\n", "-E changes nothing");
    expect(A("-F", "a.b"), "a.b\naxb\n", 0, "a.b\n", "-F: a dot is a dot");
    expect(A("-Fw", "a.b"), "a.bc a.b\n", 0, "a.bc a.b\n", "-F -w");
    expect(A("-G", "a+b"), "a+b\naab\n", 0, "a+b\n", "-G: BRE, where + is a literal");
    expect(A("a+b"), "a+b\naab\n", 0, "aab\n", "ERE: + repeats");
    expect(A("-G", "-e", "zz", "-e", "^a"), "ab\nba\n", 0, "ab\n", "-G with two patterns keeps the second's anchor");
    expect(A("-Gow", "fo*"), "foox foo\n", 0, "foo\n", "-G -w -o");
    expect(A("-e", "foo", "-e", "bar", "a.txt"), 0, 0, "foo\nxfoo foo-x\nFOO bar\nlast foo\n", "-e twice: either");
    expect(A("-c", "-e", "", "-e", "zz"), "x\ny\n", 0, "2\n", "-e '' matches every line");
    expect(A("-o", "b*"), "ab\n", 0, "b\n", "-o skips empty matches");
    expect(A("-e", "-x"), "a-x\n", 0, "a-x\n", "-e takes a pattern starting with -");
    expect(A("--", "-x"), "a-x\n", 0, "a-x\n", "-- before a pattern starting with -");
    expect(A("-c", "END"), g_long, 0, "1\n", "a line past the old 1 KiB is matched in full");
    expect(A("-ic", "-e", "error", "-e", "warning", "-e", "failed", "-e", "timeout", "-e", "refused",
             "-e", "denied", "-e", "invalid", "-e", "missing", "-e", "aborted", "-e", "needle"),
           "a NEEDLE\nhay\n", 0, "1\n", "-i with ten -e: past the regex's old 64 classes");
    size_t cap = 400 * 8 + 16;
    char *words = malloc(cap);
    if (words) {
        char *w = words;
        for (int i = 0; i < 400; i++) w += snprintf(w, cap - (size_t)(w - words), "word%d\n", i);
        strlcpy(w, "needle", cap - (size_t)(w - words));
        expect(A("-iFc", words), "a NEEDLE\nhay\n", 0, "1\n",
               "-F with 401 words in one pattern: past the old 2048 instructions");
        free(words);
    }
    expect(A("-o", "xEND"), g_long, 0, "xEND\n", "and its end printed");
}

static void files(void) {
    expect(A("-l", "foo", "a.txt", "d/none.txt", "d/c.log"), 0, 0, "a.txt\nd/c.log\n", "-l");
    expect(A("-L", "foo", "a.txt", "d/none.txt", "d/c.log"), 0, 0, "d/none.txt\n", "-L");
    expect(A("-q", "foo", "a.txt"), 0, 0, "", "-q, a match");
    expect(A("-q", "zzz", "a.txt"), 0, 1, "", "-q, none");
    expect(A("foo", "nosuch", "a.txt"), 0, 2, "a.txt:foo\na.txt:xfoo foo-x\na.txt:last foo\n",
           "a missing file is exit 2, the rest still searched");
    expect(A("-q", "foo", "nosuch", "a.txt"), 0, 0, "", "-q: a match wins over a missing file");
    expect(A("foo", "d"), 0, 2, "", "a folder without -r is an error");
    expect(A("-H", "foo", "d/c.log"), 0, 0, "d/c.log:foo log\n", "-H");
    expect(A("-H", "foo"), "foo\n", 0, "(standard input):foo\n", "-H on stdin");
    expect(A("-h", "foo", "a.txt", "d/c.log"), 0, 0, "foo\nxfoo foo-x\nlast foo\nfoo log\n", "-h");
    expect(A("foo", "-", "d/c.log"), "foo in\n", 0, "(standard input):foo in\nd/c.log:foo log\n", "- is stdin");

    expect(A("foo", "bin.dat"), 0, 0, "", "a binary file's match is reported, not printed");
    expect(A("-c", "foo", "bin.dat"), 0, 0, "2\n", "-c on a binary file counts");
    expect(A("-a", "-o", "foo", "bin.dat"), 0, 0, "foo\nfoo\n", "-a: a binary file's lines, past the NUL");
    expect(A("-a", "-c", "^foo", "bin.dat"), 0, 0, "1\n", "-a: a NUL is not a line start");
    expect(A("-I", "foo", "bin.dat"), 0, 1, "", "-I skips a binary file");
    expect(A("-l", "foo", "bin.dat"), 0, 0, "bin.dat\n", "-l on a binary file");

    expect(A("-Z", "foo"), "", 2, "", "an unknown option is a usage error");
    expect(A("-q"), "", 2, "", "no PATTERN is a usage error");
    int got = run(A("--help"), 0);
    utest_checkf(got == 0 && strstr(g_out, "--files-with-matches"), "--help lists the options");
}

static void trees(void) {
    expect_sorted(A("-r", "foo", "d"), 0, "d/b.txt:foo here\nd/c.log:foo log\nd/skip/x.txt:foo skipped\nd/sub/e.txt:deep foo\n", "-r");
    expect_sorted(A("-rh", "foo", "d"), 0, "deep foo\nfoo here\nfoo log\nfoo skipped\n", "-r -h");
    expect_sorted(A("-rl", "foo", "d"), 0, "d/b.txt\nd/c.log\nd/skip/x.txt\nd/sub/e.txt\n", "-r -l");
    expect_sorted(A("-rc", "foo", "d"), 0, "d/b.txt:1\nd/c.log:1\nd/none.txt:0\nd/skip/x.txt:1\nd/sub/e.txt:1\n", "-r -c");
    expect_sorted(A("-r", "--include=*.txt", "foo", "d"), 0, "d/b.txt:foo here\nd/skip/x.txt:foo skipped\nd/sub/e.txt:deep foo\n", "--include");
    expect_sorted(A("-r", "--exclude=*.log", "--exclude=n*", "foo", "d"), 0, "d/b.txt:foo here\nd/skip/x.txt:foo skipped\nd/sub/e.txt:deep foo\n", "--exclude, twice");
    expect_sorted(A("-r", "--exclude-dir=sub", "foo", "d"), 0, "d/b.txt:foo here\nd/c.log:foo log\nd/skip/x.txt:foo skipped\n", "--exclude-dir");
    expect_sorted(A("-R", "deep", "d"), 0, "d/sub/e.txt:deep foo\n", "-R");
    expect_sorted(A("-r", "deep"), 0, "d/sub/e.txt:deep foo\n", "-r with no FILE searches . without ./");
    expect(A("-r", "deep", "d/sub/e.txt"), 0, 0, "deep foo\n", "-r on one file: no name");
}

int main(void) {
    utest_begin("grep_test", "/bin/grep's flags, files and folder walk", UTEST_VERDICT_FILE);
    if (!tmppath(g_dir, sizeof g_dir, TMP_VOLATILE, "greptest")) {
        utest_check(0, "a scratch path");
        return utest_end();
    }
    mkdir(g_dir, 0755);
    if (chdir(g_dir) != 0) {
        utest_check(0, "into the scratch folder");
        return utest_end();
    }
    g_long = malloc(3005);
    if (!g_long) { utest_check(0, "memory for the long line"); return utest_end(); }
    memset(g_long, 'x', 3000);
    memcpy(g_long + 3000, "END\n", 5);
    fixture();
    matching();
    files();
    trees();
    cleanup();
    chdir("/");
    rmdir(g_dir);
    return utest_end();
}
