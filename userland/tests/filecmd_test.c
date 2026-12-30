// /bin/cp, mv, df, tail -f and less's reading, run as children on real
// files: several sources into a folder, -n, -v and what is refused, with
// the errors on fd 2 and only there. (-i asks on a terminal: ttycmd_test.)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "rt/sys.h"
#include "signal_abi.h"
#include "base/utmppath.h"
#include "base/utest.h"

static char g_dir[128];
static char g_out[8192], g_err[2048];
static size_t g_total;   // bytes of output, however many were kept

// fd 0 is /dev/null: `less` pages on any terminal it is given.
static int start(char *const *argv, int out_fd, int err_fd) {
    char path[32];
    snprintf(path, sizeof path, "/bin/%s", argv[0]);
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.env = environ;
    o.stdin_fd = open("/dev/null", O_RDONLY);
    o.stdout_fd = out_fd;
    o.stderr_fd = err_fd;
    int pid = sys_spawn_opts(path, &o);
    close(o.stdin_fd);
    return pid;
}

static int run(char *const *argv) {
    int out[2], err = open("err", O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (err < 0 || pipe(out) != 0) return -1000;
    int pid = start(argv, out[1], err);
    close(out[1]);
    size_t n = 0;
    char buf[1024];
    ssize_t r;
    g_total = 0;
    while ((r = read(out[0], buf, sizeof buf)) > 0) {
        g_total += (size_t)r;
        if (n + (size_t)r < sizeof g_out) { memcpy(g_out + n, buf, (size_t)r); n += (size_t)r; }
    }
    g_out[n] = '\0';
    close(out[0]);
    int code = -1000;
    if (pid > 0) sys_waitpid(pid, &code);
    lseek(err, 0, SEEK_SET);
    r = read(err, g_err, sizeof g_err - 1);
    g_err[r > 0 ? r : 0] = '\0';
    close(err);
    return code;
}

#define A(...) ((char *const[]){ __VA_ARGS__, 0 })

static void put(const char *p, const char *text, int how) {
    int fd = open(p, O_WRONLY | O_CREAT | how, 0644);
    if (fd >= 0) { write(fd, text, strlen(text)); close(fd); }
}

static int holds(const char *p, const char *text) {
    char b[64];
    int fd = open(p, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, b, sizeof b);
    close(fd);
    return n == (ssize_t)strlen(text) && !memcmp(b, text, (size_t)n);
}

static int there(const char *p) { return access(p, F_OK) == 0; }

#define CHECK(ok, what) \
    utest_checkf(ok, "%s (exit %d, out '%.160s', err '%.160s')", what, code, g_out, g_err)

static void copies(void) {
    int code;
    put("a", "one", O_TRUNC);
    put("b", "two", O_TRUNC);
    mkdir("d", 0755);
    code = run(A("cp", "a", "b", "d"));
    CHECK(code == 0 && holds("d/a", "one") && holds("d/b", "two") && !g_out[0], "cp a b d copies both");
    code = run(A("cp", "a", "b", "c"));
    CHECK(code == 1 && !there("c") && strstr(g_err, "is not a folder") && !g_out[0],
          "cp a b FILE is refused, on fd 2");
    put("a", "new", O_TRUNC);
    code = run(A("cp", "-n", "a", "b", "d"));
    CHECK(code == 0 && holds("d/a", "one"), "cp -n replaces nothing");
    code = run(A("cp", "-v", "a", "d"));
    CHECK(code == 0 && holds("d/a", "new") && !strcmp(g_out, "'a' -> 'd/a'\n"), "cp -v names it");
    code = run(A("cp", "-i", "b", "d/a"));
    CHECK(code == 1 && holds("d/a", "new") && strstr(g_err, "no terminal"), "cp -i with nobody to ask replaces nothing");
    code = run(A("cp", "-in", "b", "d/a"));
    CHECK(code == 0 && holds("d/a", "new"), "cp -in: one word, and -n is as good as last");
    code = run(A("cp", "a", "nope", "b", "d"));
    CHECK(code == 1 && strstr(g_err, "nope") && holds("d/b", "two"), "a missing source is said, the rest copied");
    code = run(A("cp", "d", "e"));
    CHECK(code == 1 && strstr(g_err, "use -r"), "a folder without -r is refused");
    code = run(A("cp", "-R", "d", "a", "e"));
    CHECK(code == 1 && !there("e"), "several sources need the folder to exist");
    mkdir("e", 0755);
    code = run(A("cp", "-Rv", "d", "a", "e"));
    CHECK(code == 0 && holds("e/d/b", "two") && holds("e/a", "new") && strstr(g_out, "'d' -> 'e/d'\n"),
          "cp -Rv DIR FILE FOLDER");
    put("d/b", "changed", O_TRUNC);
    put("d/x", "extra", O_TRUNC);
    code = run(A("cp", "-rn", "d", "e"));
    CHECK(code == 0 && holds("e/d/b", "two") && holds("e/d/x", "extra"), "cp -rn fills a tree in, replacing nothing");
    mkdir("d2", 0755);
    put("d2/a", "other", O_TRUNC);
    mkdir("m", 0755);
    code = run(A("cp", "a", "d2/a", "m"));
    CHECK(code == 1 && holds("m/a", "new") && strstr(g_err, "same name"), "two sources of one name: the first stays");
    code = run(A("cp", "-r", "d/", "d2/", "m"));
    CHECK(code == 0 && holds("m/d/b", "changed") && holds("m/d2/a", "other") && !there("m/b"),
          "cp -r d/ d2/ FOLDER: a folder named with its slash keeps its name");
    code = run(A("cp", "-r", "d2", "m/a"));
    CHECK(code == 1 && holds("m/a", "new"), "cp -r never puts a folder over a file");
    code = run(A("cp", "a"));
    CHECK(code == 2, "cp with one name is a usage error");
}

enum { OLD = 1000000000, OLD_NS = 123456789 };   // 2001-09-09

static void age(const char *p) {
    struct timespec t[2] = { { .tv_sec = OLD, .tv_nsec = OLD_NS }, { .tv_sec = OLD, .tv_nsec = OLD_NS } };
    utimensat(AT_FDCWD, p, t, 0);
}

static struct stat at(const char *p) {
    struct stat st;
    memset(&st, 0, sizeof st);
    stat(p, &st);
    return st;
}

static int old(const char *p) { return at(p).st_mtime == OLD; }

// What cp -p, cp -a and a move to another disk keep, and a plain cp does
// not. The folder is dated and closed (0555) in the source: a copy that set
// either BEFORE the files went in would be dated now, or empty.
__attribute__((noinline)) static void keeps_file(void) {
    int code;
    put("k", "kept", O_TRUNC);
    chown("k", 1000, 1000);
    chmod("k", 0640);
    age("k");
    code = run(A("cp", "k", "k1"));
    CHECK(code == 0 && !old("k1") && at("k1").st_uid == getuid(), "a plain cp is dated now, and its maker's");
    code = run(A("cp", "-p", "k", "k2"));
    struct stat s = at("k2");
    CHECK(code == 0 && holds("k2", "kept") && s.st_mtime == OLD && s.st_mtim.tv_nsec == OLD_NS &&
          (s.st_mode & 07777) == 0640 && s.st_uid == 1000 && s.st_gid == 1000,
          "cp -p keeps the date to the nanosecond, the mode and the owner");
}

// touch's -d, -r and -c, and that an option is never taken for a file's
// name: `touch --help` once made a file called --help.
__attribute__((noinline)) static void touches(void) {
    int code = run(A("touch", "-d", "2001-09-09T01:46:40Z", "t1"));
    CHECK(code == 0 && old("t1") && at("t1").st_mtim.tv_nsec == 0, "touch -d creates a file with that date");
    age("t1");
    code = run(A("touch", "-r", "t1", "t2"));
    CHECK(code == 0 && old("t2") && at("t2").st_mtim.tv_nsec == OLD_NS, "touch -r gives another file's date, to the nanosecond");
    code = run(A("touch", "t2"));
    CHECK(code == 0 && at("t2").st_mtime > OLD, "a plain touch dates a file now");
    code = run(A("touch", "-c", "t3"));
    CHECK(code == 0 && access("t3", F_OK) != 0, "touch -c creates nothing");
    code = run(A("touch", "-d", "soon", "t3"));
    CHECK(code == 1 && strstr(g_err, "invalid date 'soon'") && access("t3", F_OK) != 0, "a date it cannot read is refused, and nothing made");
    code = run(A("touch", "--help"));
    CHECK(code == 0 && strstr(g_out, "Usage: touch") && access("--help", F_OK) != 0, "touch --help is the help, not a file");
    code = run(A("touch", "-z", "t3"));
    CHECK(code == 2 && access("-z", F_OK) != 0 && access("t3", F_OK) != 0, "an unknown option is refused, and nothing made");
    code = run(A("touch", "--", "-z"));
    CHECK(code == 0 && access("-z", F_OK) == 0, "after -- a name may start with a dash");
}

// On the disk: a RAM disk has no hard links.
#define T "/var/tmp/filecmd.d"

// /boot is FAT32, which has no permission bits: what stat makes up for it
// is not the file's to keep, and must not undo the person's umask.
__attribute__((noinline)) static void keeps_fat(void) {
    mode_t mask = umask(077);
    int code = run(A("cp", "-p", "/boot/grub/grub.cfg", "g"));
    umask(mask);
    CHECK(code == 0 && at("g").st_mtime == at("/boot/grub/grub.cfg").st_mtime && !(at("g").st_mode & 0077),
          "cp -p from a FAT disk keeps the date, and the mode is the umask's");
}

__attribute__((noinline)) static void keeps_tree(void) {
    int code;
    run(A("rm", "-rf", T));
    mkdir(T, 0755);
    mkdir(T "/kt", 0755);
    mkdir(T "/kt/sub", 0755);
    put(T "/kt/sub/one", "same", O_TRUNC);
    int two = link(T "/kt/sub/one", T "/kt/two");
    age(T "/kt/two");
    age(T "/kt/sub");
    chmod(T "/kt/sub", 0555);
    age(T "/kt");
    code = run(A("cp", "-a", T "/kt", T "/ka"));
    CHECK(code == 0 && two == 0 && old(T "/ka") && old(T "/ka/sub") && (at(T "/ka/sub").st_mode & 07777) == 0555 &&
          old(T "/ka/two") && holds(T "/ka/sub/one", "same"),
          "cp -a keeps the folders' dates and modes, their files in them");
    CHECK(at(T "/ka/two").st_ino == at(T "/ka/sub/one").st_ino && at(T "/ka/two").st_nlink == 2,
          "...and two names of one file are one file there");
    code = run(A("cp", "-rp", T "/kt", T "/kp"));
    CHECK(code == 0 && old(T "/kp/two") && at(T "/kp/two").st_ino != at(T "/kp/sub/one").st_ino &&
          holds(T "/kp/two", "same"), "cp -rp makes them two");

    // A RAM disk mounted inside the tree: its files' inode numbers are some
    // of the first disk's, and no name is linked across the two.
    mkdir(T "/kt/disk", 0755);
    int up = run(A("mount", "-t", "ramfs", "none", T "/kt/disk"));
    for (int i = 0; i < 40; i++) {
        char p[64], text[8];
        snprintf(p, sizeof p, T "/kt/disk/f%d", i);
        snprintf(text, sizeof text, "n%d", i);
        put(p, text, O_TRUNC);
    }
    CHECK(at(T "/kt/disk").st_dev && at(T "/kt/disk").st_dev != at(T "/kt").st_dev &&
          at(T "/kt/disk/f1").st_dev == at(T "/kt/disk").st_dev, "st_dev tells the two disks apart");
    code = run(A("cp", "-a", T "/kt", T "/kd"));
    int right = 0;
    for (int i = 0; i < 40; i++) {
        char p[64], text[8];
        snprintf(p, sizeof p, T "/kd/disk/f%d", i);
        snprintf(text, sizeof text, "n%d", i);
        right += holds(p, text);
    }
    CHECK(up == 0 && code == 0 && right == 40 && at(T "/kd/two").st_nlink == 2 &&
          at(T "/kd/two").st_ino == at(T "/kd/sub/one").st_ino && holds(T "/kd/two", "same"),
          "cp -a over two disks keeps one disk's links, and every file is its own");
    run(A("umount", T "/kt/disk"));
}

// Another account, which may not give a file away: the copy is its own,
// without a word, and the set-id bit does not come along.
__attribute__((noinline)) static void keeps_not_mine(void) {
    int code;
    char to[64], from[160];
    snprintf(from, sizeof from, "%s/ks", g_dir);
    snprintf(to, sizeof to, "/home/user/filecmd-%d", getpid());
    put("ks", "set", O_TRUNC);
    chmod("ks", 04755);
    age("ks");
    code = run(A("runuser", "-u", "user", "cp", "-p", from, to));
    struct stat s = at(to);
    CHECK(code == 0 && !g_err[0] && s.st_mtime == OLD && s.st_uid == 1000 && (s.st_mode & 07777) == 0755,
          "cp -p by an account that may not set the owner: its own file, dated, no set-id bit");
    unlink(to);
}

// Between two disks a move is a copy; this one's has no hard links, so the
// second name has to become a file of its own.
__attribute__((noinline)) static void keeps_move(void) {
    int code = run(A("mv", T "/ka", "km"));
    CHECK(code == 0 && !there(T "/ka") && old("km") && old("km/sub") &&
          (at("km/sub").st_mode & 07777) == 0555 && old("km/two") && holds("km/two", "same") &&
          holds("km/sub/one", "same"), "mv to another disk keeps dates and modes, and both names' contents");
    run(A("rm", "-rf", T));
}

static void moves(void) {
    int code;
    mkdir("t", 0755);
    code = run(A("mv", "-v", "a", "b", "t"));
    CHECK(code == 0 && holds("t/a", "new") && holds("t/b", "two") && !there("a") && !there("b") &&
          !strcmp(g_out, "'a' -> 't/a'\n'b' -> 't/b'\n"), "mv -v a b FOLDER");
    put("a", "again", O_TRUNC);
    code = run(A("mv", "-n", "a", "t"));
    CHECK(code == 0 && holds("t/a", "new") && holds("a", "again"), "mv -n leaves both");
    code = run(A("mv", "a", "d2/a", "t"));
    CHECK(code == 1 && holds("t/a", "again") && holds("d2/a", "other"), "mv never puts one source over another");
    code = run(A("mv", "-n", "d2", "t/b"));
    CHECK(code == 1 && holds("t/b", "two") && there("d2/a"), "mv never puts a folder over a file");
    code = run(A("mv", "nope", "t"));
    CHECK(code == 1 && strstr(g_err, "nope") && !g_out[0], "mv's error is on fd 2");
}

static int lines(const char *s) { int n = 0; for (; *s; s++) n += *s == '\n'; return n; }

static void rest(void) {
    int code = run(A("df", "."));
    CHECK(code == 0 && lines(g_out) == 2, "df PATH is the header and one filesystem");
    code = run(A("df", "/", ".", "/"));
    CHECK(code == 0 && lines(g_out) >= 2 && lines(g_out) <= 3, "df PATH... says each filesystem once");
    code = run(A("df", "/no/such"));
    CHECK(code == 1 && !g_out[0] && strstr(g_err, "/no/such"), "df MISSING fails, printing no table");
    code = run(A("ls", "/no/such"));
    CHECK(code != 0 && !g_out[0] && strstr(g_err, "/no/such"), "ls's error is on fd 2");

    // less held 256 KB; with no terminal it writes everything through.
    FILE *f = fopen("big", "w");
    for (int i = 0; i < 50000; i++) fputs("123456789\n", f);
    fclose(f);
    code = run(A("less", "big"));
    CHECK(code == 0 && g_total == 500000, "less passes 500,000 bytes");
    g_out[0] = '\0';
}

// Waits up to 5 s for `want` to have come down `fd`.
static int comes(int fd, char *acc, size_t cap, const char *want) {
    for (int t = 0; t < 5000; t += 20) {
        size_t n = strlen(acc);
        int r = (int)sys_read(fd, acc + n, cap - 1 - n);
        if (r > 0) acc[n + (size_t)r] = '\0';
        if (strstr(acc, want)) return 1;
        sys_sleep_ms(20);
    }
    return 0;
}

static void follows(void) {
    static char acc[2048];
    put("log", "l1\nl2\nl3\n", O_TRUNC);
    put("log2", "m1\n", O_TRUNC);
    int out[2], err = open("err", O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (pipe(out) != 0) { utest_check(0, "a pipe"); return; }
    sys_set_nonblock(out[0], 1);
    int pid = start(A("tail", "-1", "-f", "log", "log2"), out[1], err);
    close(out[1]);
    utest_checkf(comes(out[0], acc, sizeof acc, "l3\n\n==> log2 <==\nm1\n") && !strstr(acc, "l2"),
                 "tail -1 -f starts with the last line of each ('%s')", acc);
    put("log2", "m2\n", O_APPEND);
    utest_checkf(comes(out[0], acc, sizeof acc, "m1\nm2\n"), "...prints what is added, no header again ('%s')", acc);
    put("log", "l4\n", O_APPEND);
    utest_checkf(comes(out[0], acc, sizeof acc, "\n==> log <==\nl4\n"), "...names the file when it changes ('%s')", acc);
    put("log", "n\n", O_TRUNC);
    utest_checkf(comes(out[0], acc, sizeof acc, "l4\nn\n"), "...and starts over in one cut short ('%s')", acc);
    int code = 0;
    utest_check(sys_waitpid_check(pid, &code) == SYS_RETRY, "...running until it is told to end");
    sys_kill(pid, SIGTERM);
    sys_waitpid(pid, &code);
    close(out[0]);
    close(err);
}

int main(void) {
    utest_begin("filecmd_test", "cp, mv, df, tail -f, and errors on fd 2", UTEST_VERDICT_FILE);
    snprintf(g_dir, sizeof g_dir, "%s", utest_path(TMP_VOLATILE, "filecmd.d"));
    run(A("rm", "-rf", g_dir));
    mkdir(g_dir, 0755);
    if (chdir(g_dir) != 0) { utest_check(0, "a folder to work in"); return utest_end(); }
    copies();
    keeps_file();
    touches();
    keeps_fat();
    keeps_tree();
    keeps_not_mine();
    keeps_move();
    moves();
    rest();
    follows();
    chdir("/");
    run(A("rm", "-rf", g_dir));
    unlink("/err");
    return utest_end();
}
