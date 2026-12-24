// service, killall, pkill, pgrep, hexdump, uname, hostname, realpath, mktemp, file,
// cal and nohup, run as children; and watch and nohup on a pty, read as
// the bytes they paint.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include "rt/sys.h"
#include "base/uhostname.h"
#include "base/utmppath.h"
#include "base/utest.h"

static char g_out[16384], g_err[2048];
static int code;

#define A(...) ((char *const[]){ __VA_ARGS__, 0 })

static int start(char *const *argv, int in, int out, int err, int flags) {
    char path[64];
    snprintf(path, sizeof path, argv[0][0] == '/' ? "%s" : "/bin/%s", argv[0]);
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.env = environ;
    o.stdin_fd = in;
    o.stdout_fd = out;
    o.stderr_fd = err;
    o.pgid = flags;
    return sys_spawn_opts(path, &o);
}

static void run_in(int in, char *const *argv) {
    int out[2], err = open("err", O_RDWR | O_CREAT | O_TRUNC, 0644);
    code = -1000;
    g_out[0] = g_err[0] = '\0';
    if (err < 0 || pipe(out) != 0) return;
    int pid = start(argv, in, out[1], err, 0);
    close(out[1]);
    size_t n = 0;
    ssize_t r;
    while (n < sizeof g_out - 1 && (r = read(out[0], g_out + n, sizeof g_out - 1 - n)) > 0) n += (size_t)r;
    g_out[n] = '\0';
    close(out[0]);
    if (pid > 0) sys_waitpid(pid, &code);
    lseek(err, 0, SEEK_SET);
    r = read(err, g_err, sizeof g_err - 1);
    g_err[r > 0 ? r : 0] = '\0';
    close(err);
}

static void run(char *const *argv) {
    int in = open("/dev/null", O_RDONLY);
    run_in(in, argv);
    close(in);
}

#define CHECK(ok, what) \
    utest_checkf((ok) != 0, "%s (exit %d, out '%.300s', err '%.160s')", what, code, g_out, g_err)

static void put(const char *p, const void *b, size_t n) {
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { write(fd, b, n); close(fd); }
}

static int is(const char *want) { return !strcmp(g_out, want); }

// --- service, asked first by an ordinary account ------------------------

// The signal to init is root's alone; the first reader after a boot is
// usually not root, so the status must come over init's channel.
static void service_as_user(void) {
    struct stat st;
    unlink("/run/init.status");
    utest_check(stat("/run/init.status", &st) != 0, "no status published");
    run(A("runuser", "-u", "user", "service"));
    // Not CHECK: the table's FAILS column reads as a failure to usertest_run.
    utest_checkf(code == 0 && !strncmp(g_out, "# NAME", 6) && strstr(g_out, "\nprivd "),
                 "service lists the services for an ordinary account (exit %d, %d bytes)", code, (int)strlen(g_out));
}

// --- processes by name -------------------------------------------------

// A copy of /bin/sleep under a name nothing else has.
static int sleeper(const char *name) {
    char path[160], cwd[128];
    run(A("cp", "/bin/sleep", (char *)name));
    if (!getcwd(cwd, sizeof cwd)) return -1;
    snprintf(path, sizeof path, "%s/%s", cwd, name);
    return start(A(path, "60"), -1, -1, -1, PGID_NEW);
}

static int died_of(int pid) {   // the signal, 0 while it runs
    for (int t = 0; t < 3000; t += 20) {
        int c;
        if (sys_waitpid_check(pid, &c) == pid) return c >= 128 ? c - 128 : -1;
        sys_sleep_ms(20);
    }
    return 0;
}

static int runs(int pid) { int c; return sys_waitpid_check(pid, &c) == SYS_RETRY; }

static void processes(void) {
    int a = sleeper("zqsleep_one"), b = sleeper("zqsleep_two");
    char want[64];
    utest_check(a > 0 && b > 0, "two sleepers");
    run(A("pgrep", "zqsleep"));
    snprintf(want, sizeof want, "%d\n%d\n", a < b ? a : b, a < b ? b : a);
    CHECK(code == 0 && is(want), "pgrep prints the pids a pattern matches");
    run(A("pgrep", "-l", "ZQ.*one$"));
    CHECK(code == 1 && is(""), "...and nothing, exit 1, in another case");
    run(A("pgrep", "-il", "ZQ.*one$"));
    snprintf(want, sizeof want, "%d zqsleep_one\n", a);
    CHECK(code == 0 && is(want), "-i takes any case, -l adds the name");
    run(A("pgrep", "-c", "-x", "zqsleep"));
    CHECK(code == 1 && is("0\n"), "-x wants the whole name");
    run(A("pgrep", "-d", ",", "zqsleep"));
    CHECK(strchr(g_out, ',') && g_out[strlen(g_out) - 1] == '\n', "-d puts a string between them");
    run(A("pgrep", "("));
    CHECK(code == 2 && strstr(g_err, "not a regular expression"), "a broken pattern is refused");
    run(A("pkill"));
    CHECK(code == 2 && runs(a) && runs(b), "pkill with no pattern is refused, and hits nothing");
    run(A("killall", "zqsleep"));
    CHECK(code == 1 && strstr(g_err, "zqsleep: no process found") && runs(a), "killall wants the whole name");
    run(A("killall", "-i", "zqsleep_one"));
    CHECK(code == 1 && runs(a), "killall -i with nobody to ask signals nothing");
    run(A("killall", "-v", "-KILL", "zqsleep_one"));
    CHECK(code == 0 && strstr(g_out, "with SIGKILL") && died_of(a) == SIGKILL, "killall -KILL ends that one");
    utest_check(runs(b), "...and not its neighbour");
    run(A("pkill", "-e", "^zqsleep"));
    CHECK(code == 0 && strstr(g_out, "zqsleep_two killed") && died_of(b) == SIGTERM, "pkill ends it by pattern, with TERM");
    run(A("pkill", "zqsleep"));
    CHECK(code == 1, "pkill with nothing left exits 1");
    unlink("zqsleep_one");
    unlink("zqsleep_two");
}

// --- files ---------------------------------------------------------------

static void hex(void) {
    put("h", "Hello.\n\xff" "12345678more", 20);
    run(A("hexdump", "h"));
    CHECK(code == 0 && is("00000000  48 65 6c 6c 6f 2e 0a ff  31 32 33 34 35 36 37 38  |Hello...12345678|\n"
                          "00000010  6d 6f 72 65                                       |more|\n"
                          "00000014\n"), "hexdump's lines are hexdump -C's");
    run(A("hexdump", "-s", "0x10", "-n", "2", "h"));
    CHECK(is("00000010  6d 6f                                             |mo|\n00000012\n"), "-s and -n");
    static char z[64];
    put("z", z, sizeof z);
    run(A("hexdump", "z"));
    CHECK(strstr(g_out, "|................|\n*\n00000040\n"), "repeated lines are one *");
    run(A("hexdump", "-v", "z"));
    CHECK(!strchr(g_out, '*'), "...but not with -v");
    run(A("hexdump", "h", "z"));
    CHECK(strstr(g_out, "00000010  6d 6f 72 65 00 00") && strstr(g_out, "00000054\n"), "files run on into each other");
    int in = open("h", O_RDONLY);
    run_in(in, A("hexdump", "-n", "1"));
    close(in);
    CHECK(strstr(g_out, "|H|\n00000001\n"), "standard input");
    run(A("hexdump", "-n", "9z", "h"));
    CHECK(code == 2, "a bad number is refused");
}

static void kinds(void) {
    static const unsigned char BMP[58] = { 'B', 'M', 58, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0,
                                           1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 24, 0 };
    put("pic.txt", BMP, sizeof BMP);
    put("t", "plain\n", 6);
    put("u", "h\xc3\xa4n\r\n", 6);
    put("l", "h\xe4n\n", 4);
    put("s", "#!/bin/tosh\necho\n", 17);
    put("b", "\0\1\2", 3);
    put("e", "", 0);
    mkdir("d", 0755);
    static const struct { char *path, *want; } K[] = {
        { "pic.txt", "BMP image, 1 x 1\n" }, { "t", "ASCII text\n" }, { "u", "UTF-8 text, CRLF line ends\n" },
        { "l", "8-bit text, not UTF-8\n" }, { "s", "/bin/tosh script, ASCII text\n" }, { "b", "data\n" },
        { "e", "empty\n" }, { "d", "directory\n" }, { "/dev/null", "character device\n" },
        { "/bin/ls", "ELF 64-bit program, x86-64, dynamically linked\n" },
        { "/bin/init", "ELF 64-bit program, x86-64\n" },
        { "/lib/libc.so", "ELF 64-bit shared library, x86-64\n" },
        { "/usr/lib/crt0.o", "ELF 64-bit object file, x86-64\n" }, { "/usr/lib/libm.a", "static library\n" },
    };
    for (unsigned i = 0; i < sizeof K / sizeof K[0]; i++) {
        char what[96];
        run(A("file", "-b", K[i].path));
        snprintf(what, sizeof what, "file: %s is %.*s", K[i].path, (int)strlen(K[i].want) - 1, K[i].want);
        CHECK(code == 0 && is(K[i].want), what);
    }
    run(A("file", "t", "pic.txt", "none"));
    CHECK(code == 1 && is("t:       ASCII text\npic.txt: BMP image, 1 x 1\n") && strstr(g_err, "file: none:"),
          "names stand in a column, and a missing file is an error");
    static char *const JUNK[] = { "pic.txt", "t", "u", "l", "s", "b", "e", "h", "z" };
    for (unsigned i = 0; i < sizeof JUNK / sizeof JUNK[0]; i++) unlink(JUNK[i]);
}

static void paths(const char *dir) {
    char want[200];
    run(A("realpath", "d/../d/./x"));
    snprintf(want, sizeof want, "%s/d/x\n", dir);
    CHECK(code == 0 && is(want), "realpath: the last part need not exist");
    run(A("realpath", "no/x"));
    CHECK(code == 1 && is("") && strstr(g_err, "realpath: no/x:"), "...its folder must");
    run(A("realpath", "-e", "d/x"));
    CHECK(code == 1, "...and all of it with -e");
    run(A("realpath", "-m", "no/x/../y"));
    snprintf(want, sizeof want, "%s/no/y\n", dir);
    CHECK(code == 0 && is(want), "...and none of it with -m");
    run(A("realpath", "/nothere"));
    CHECK(code == 0 && is("/nothere\n"), "a name in / has / for its folder");

    struct stat st;
    char one[200];
    run(A("mktemp", "-p", "d"));
    strlcpy(one, g_out, sizeof one);
    one[strcspn(one, "\n")] = '\0';
    CHECK(code == 0 && !strncmp(one, "d/tmp.", 6) && stat(one, &st) == 0 && !S_ISDIR(st.st_mode) &&
          (st.st_mode & 0777) == 0600 && !st.st_size, "mktemp makes an empty file, 0600");
    run(A("mktemp", "-p", "d"));
    g_out[strcspn(g_out, "\n")] = '\0';
    CHECK(code == 0 && strcmp(one, g_out), "...another each time");
    unlink(one);
    unlink(g_out);
    run(A("mktemp", "-d", "f.XXXXXX"));
    g_out[strcspn(g_out, "\n")] = '\0';
    CHECK(code == 0 && stat(g_out, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & 0777) == 0700, "-d a folder, 0700");
    rmdir(g_out);
    run(A("mktemp", "-u", "g.XXXXXX"));
    g_out[strcspn(g_out, "\n")] = '\0';
    CHECK(code == 0 && g_out[0] == 'g' && stat(g_out, &st) != 0, "-u only a name");
    run(A("mktemp", "abc"));
    CHECK(code == 2, "a template with no XXXXXX is refused");
    run(A("mktemp", "no/a.XXXXXX"));
    CHECK(code == 1 && g_err[0], "a folder that is not there is an error");
    rmdir("d");
}

// --- the system ----------------------------------------------------------

static void names(void) {
    char host[UHOSTNAME_MAX + 1], want[256];
    uhostname_get(host, sizeof host);
    run(A("hostname"));
    snprintf(want, sizeof want, "%s\n", host);
    CHECK(code == 0 && is(want), "hostname prints the setting");
    run(A("hostname", "-bad-"));
    CHECK(code != 0, "a bad name is refused");
    run(A("hostname", "my_pc"));
    CHECK(code == 1 && strstr(g_err, "is not a name"), "...and said to be one");
    run(A("uname"));
    CHECK(code == 0 && is("SaunaOS\n"), "uname is the system's name");
    struct query_version v;
    memset(&v, 0, sizeof v);
    sys_query_record(QUERY_VERSION, 0, &v, sizeof v);
    run(A("uname", "-a"));
    snprintf(want, sizeof want, "SaunaOS %s %s %s x86_64\n", host, v.version, v.build_id);
    CHECK(code == 0 && v.version[0] && is(want), "uname -a: name, host, version, build, processor");
    run(A("uname", "-mr"));
    snprintf(want, sizeof want, "%s x86_64\n", v.version);
    CHECK(is(want), "parts come in uname's order, not the letters'");
}

// The region is pinned, so a machine set to another one passes too.
static void calendars(void) {
    setenv("LC_ALL", "fi@week=monday,weeknum=off", 1);
    run(A("cal", "12", "2026"));
    CHECK(code == 0 && is("   December 2026    \n"
                          "Mo Tu We Th Fr Sa Su\n"
                          "    1  2  3  4  5  6\n"
                          " 7  8  9 10 11 12 13\n"
                          "14 15 16 17 18 19 20\n"
                          "21 22 23 24 25 26 27\n"
                          "28 29 30 31         \n"
                          "                    \n"), "cal: a month from Monday");
    run(A("cal", "-w", "jan", "2027"));
    CHECK(strstr(g_out, "\n53              1  2  3\n 1  4  5  6"), "-w: 1 January 2027 is in week 53");
    setenv("LC_ALL", "fi@week=sunday,weeknum=off", 1);
    run(A("cal", "2", "2024"));
    CHECK(strstr(g_out, "Su Mo Tu We Th Fr Sa\n             1  2  3\n") && strstr(g_out, "25 26 27 28 29"),
          "a week from Sunday, and a leap February");
    run(A("cal", "-3", "1", "2027"));
    CHECK(strstr(g_out, "December 2026") && strstr(g_out, "January 2027") && strstr(g_out, "February 2027"),
          "-3 crosses the year");
    run(A("cal", "2027"));
    CHECK(code == 0 && strstr(g_out, "2027\n\n") && strstr(g_out, "December"), "a year");
    run(A("cal", "13", "2027"));
    CHECK(code == 2 && strstr(g_err, "not a month"), "month 13 is refused");
    unsetenv("LC_ALL");
}

// --- on a terminal --------------------------------------------------------

static char acc[64 * 1024];
static int len, mark, g_master = -1, g_slave = -1;

static int shows(const char *want, int ms) {
    for (int t = 0; t <= ms; t += 20) {
        int n = (int)sys_read(g_master, acc + len, sizeof acc - 1 - (size_t)len);
        if (n > 0) { len += n; acc[len] = '\0'; }
        if (strstr(acc + mark, want)) return 1;
        sys_sleep_ms(20);
    }
    return 0;
}

static int on_pty(char *const *argv) {
    len = mark = 0;
    acc[0] = '\0';
    int was[3];
    for (int i = 0; i < 3; i++) { was[i] = dup(i); dup2(g_slave, i); }
    int pid = start(argv, -1, -1, -1, PGID_NEW);
    for (int i = 0; i < 3; i++) { dup2(was[i], i); close(was[i]); }
    if (pid > 0) sys_tcsetpgrp(g_master, pid);
    return pid;
}

static int ended(int pid) {
    for (int t = 0; t < 5000; t += 20) {
        int c;
        shows("\x01never", 0);
        if (sys_waitpid_check(pid, &c) == pid) return c;
        sys_sleep_ms(20);
    }
    sys_kill(pid, SIGKILL);
    int c;
    sys_waitpid(pid, &c);
    return -1000;
}

static void watching(void) {
    put("w", "one\n", 4);
    int pid = on_pty(A("watch", "-n", "0.2", "-d", "cat w | cat"));
    utest_check(shows("Every 0.2 s: cat w | cat", 5000) && shows("one", 3000), "watch shows the command and its output");
    mark = len;
    put("w", "ore\n", 4);
    utest_check(shows("o\x1b[7mr\x1b[27me", 5000), "-d marks the one letter that changed");
    sys_write(g_master, "q", 1);
    utest_check(ended(pid) == 0, "q ends it");

    pid = on_pty(A("watch", "-n", "0.2", "-t", "-g", "cat w"));
    utest_check(shows("ore", 5000) && !strstr(acc, "Every"), "-t has no title");
    put("w", "two\n", 4);
    utest_check(ended(pid) == 0, "-g ends it when the output changes");

    pid = on_pty(A("watch", "-n", "0.2", "-e", "cat gone"));
    int said = shows("exited with status 1", 5000);
    utest_check(ended(pid) == 1 && said, "-e ends it when the command fails");

    run(A("cp", "/bin/sleep", "zqwatched"));
    pid = on_pty(A("watch", "./zqwatched 60"));
    int up = 0, gone = 0;
    for (int t = 0; t < 5000 && !up; t += 20) { run(A("pgrep", "-x", "zqwatched")); up = code == 0; shows("\x01", 0); }
    utest_check(up, "a command that never ends");
    sys_write(g_master, "\x03", 1);
    utest_check(ended(pid) == 0, "...is let go by Ctrl-C");
    for (int t = 0; t < 3000 && !gone; t += 20) { run(A("pgrep", "-x", "zqwatched")); gone = code == 1; sys_sleep_ms(20); }
    utest_check(gone, "...and ended, not left running");
    unlink("zqwatched");
    run(A("watch", "ls"));
    CHECK(code == 1 && strstr(g_err, "needs a terminal"), "no terminal is said");
    unlink("w");
}

static void hangups(void) {
    int pid = on_pty(A("nohup", "/bin/tosh", "-c", "echo said; sleep 60"));
    utest_check(shows("appending output to 'nohup.out'", 5000), "nohup says where the output goes");
    char b[64] = "";
    for (int t = 0; t < 5000 && !strstr(b, "said"); t += 20) {
        int fd = open("nohup.out", O_RDONLY);
        if (fd >= 0) { ssize_t n = read(fd, b, sizeof b - 1); b[n > 0 ? n : 0] = '\0'; close(fd); }
        sys_sleep_ms(20);
    }
    struct stat st;
    utest_check(stat("nohup.out", &st) == 0 && (st.st_mode & 0777) == 0600, "...a file only its owner may read");
    utest_check(!strcmp(b, "said\n") && !strstr(acc, "said"), "...and it does, not to the terminal");
    kill(-pid, SIGHUP);
    int c, gone = 0;
    for (int t = 0; t < 300 && !gone; t += 20) { gone = sys_waitpid_check(pid, &c) == pid; sys_sleep_ms(20); }
    utest_check(!gone, "SIGHUP does not end it, nor what it started");
    kill(-pid, SIGKILL);
    if (!gone) sys_waitpid(pid, &c);
    unlink("nohup.out");
    run(A("nohup", "nosuchthing"));
    CHECK(code == 127 && strstr(g_err, "nohup: nosuchthing:"), "127 when it is not found");
    run(A("nohup", "echo", "-n", "hi"));   // twice "hi" is an operand list not cut at its end
    CHECK(code == 0 && is("hi") && access("nohup.out", F_OK) != 0, "output that is no terminal's is left alone");
}

// The console's shell says how to get to the desktop, and no other does.
static void console_tip(void) {
    int pid = on_pty(A("/bin/tosh", "--console")), c;
    utest_check(shows("Type \x1b[96mdesktop\x1b[0m to ", 5000), "tosh --console says how to get to the desktop");
    kill(-pid, SIGKILL);
    sys_waitpid(pid, &c);
    pid = on_pty(A("/bin/tosh"));
    int up = shows("$ ", 5000);
    utest_check(up && !strstr(acc, "desktop"), "...and a shell anywhere else does not");
    kill(-pid, SIGKILL);
    sys_waitpid(pid, &c);
}

int main(void) {
    utest_begin("smallcmd_test", "killall to cal: the small commands", UTEST_VERDICT_FILE);
    char dir[128];
    snprintf(dir, sizeof dir, "%s", utest_path(TMP_VOLATILE, "smallcmd.d"));
    mkdir(dir, 0755);
    if (chdir(dir) != 0) { utest_check(0, "a folder of its own"); return utest_end(); }
    service_as_user();
    processes();
    hex();
    kinds();
    mkdir("d", 0755);
    paths(dir);
    names();
    calendars();
    if (sys_openpty(&g_master, &g_slave) < 0 || sys_set_nonblock(g_master, 1) < 0) {
        utest_check(0, "a pty");
    } else {
        struct tty_winsize ws = { 25, 100 };
        sys_tcsetwinsz(g_master, &ws);
        watching();
        hangups();
        console_tip();
    }
    unlink("err");
    chdir("/");
    rmdir(dir);
    return utest_end();
}
