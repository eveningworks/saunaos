// tar, gzip, gunzip, zip and unzip as a person runs them: round trips that
// keep bytes, modes and dates, pipes, a .zip added to, and what each
// refuses. SPAWNED by tools/tests/gate/usertest_run.py as root, on the
// disk: /tmp's ramfs keeps no modes.
//
// THE FIRST ARCHIVE IS GNU TAR'S, pasted below -- a reader that agrees only
// with its own writer proves nothing. It holds a mode, two dates, a hard
// link, a symbolic one, a name too long for a ustar header and an owner.
// (The libraries against Python, both ways: hostchecks/archive_hostcheck.py.)
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "rt/sys.h"
#include "base/utest.h"

static const unsigned char GNU_TGZ[] = {
    0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0xed, 0xd8, 0x4b, 0x6e, 0x83, 0x30,
    0x10, 0x06, 0x60, 0xaf, 0x73, 0x0a, 0x57, 0xdd, 0xc7, 0x1e, 0x3f, 0xb7, 0x39, 0x00, 0x97, 0xa0,
    0x31, 0x6d, 0xa2, 0x46, 0xa6, 0x32, 0xa4, 0x8b, 0x9e, 0xbe, 0x76, 0x23, 0xa4, 0x80, 0x54, 0x50,
    0x17, 0x36, 0x4a, 0x99, 0x6f, 0xe3, 0x05, 0x96, 0x70, 0xf8, 0x3d, 0x13, 0x83, 0x63, 0x24, 0x3b,
    0x1e, 0x59, 0xad, 0xd3, 0x08, 0x56, 0xf3, 0xfb, 0x71, 0x40, 0x40, 0x49, 0xad, 0x22, 0xa3, 0xd2,
    0x3c, 0x6b, 0xa5, 0x20, 0x54, 0xe7, 0x5f, 0x1a, 0x21, 0xd7, 0xae, 0xaf, 0x03, 0xa5, 0xa4, 0xf6,
    0xbe, 0x9e, 0x9b, 0xb7, 0x74, 0xfd, 0x41, 0x39, 0xd6, 0x64, 0xdf, 0x01, 0x7f, 0xce, 0x1f, 0x38,
    0x68, 0x83, 0xf9, 0x97, 0xb0, 0x67, 0x7b, 0x76, 0xa8, 0x5a, 0xff, 0x56, 0x9d, 0xfd, 0x7b, 0xa6,
    0x7b, 0xa4, 0x80, 0x8d, 0x52, 0x43, 0xde, 0xd3, 0x31, 0x6d, 0x86, 0xd1, 0x5e, 0xe0, 0x00, 0x86,
    0xc7, 0xfc, 0xab, 0x4c, 0xeb, 0x19, 0x19, 0xf2, 0x0f, 0x6d, 0xdb, 0xcf, 0xcd, 0x5b, 0xba, 0xfe,
    0xa0, 0x52, 0xfd, 0xfb, 0x95, 0xac, 0xfd, 0xdb, 0x51, 0x99, 0xfc, 0xef, 0xea, 0xff, 0x97, 0xfe,
    0xaf, 0xc7, 0xfd, 0x5f, 0x2a, 0xa3, 0x25, 0xa1, 0xbc, 0xc4, 0x03, 0xd8, 0x78, 0xff, 0xbf, 0xc4,
    0xd6, 0xbf, 0x5b, 0x7b, 0x11, 0x68, 0x35, 0x8e, 0x7d, 0x84, 0xf3, 0x67, 0xde, 0x7b, 0xdc, 0xea,
    0x9f, 0xcf, 0xd4, 0xbf, 0x8d, 0xf5, 0xaf, 0x2d, 0x08, 0x2d, 0x85, 0xb5, 0xe9, 0xfc, 0x67, 0x84,
    0xc1, 0xfa, 0x2f, 0xa1, 0x6b, 0x8e, 0xa1, 0xe9, 0xb1, 0x03, 0x6c, 0x95, 0x63, 0xe1, 0x9a, 0xfb,
    0x20, 0xb6, 0xf8, 0xfe, 0x27, 0xf4, 0xb4, 0xfe, 0x95, 0x01, 0xac, 0xff, 0x12, 0x9e, 0x9f, 0xd8,
    0xcb, 0xd9, 0x33, 0x57, 0x77, 0xa7, 0x5d, 0x73, 0x3c, 0xb5, 0x34, 0xd4, 0x1e, 0xbb, 0xc1, 0x76,
    0x38, 0xf6, 0x75, 0xc9, 0xf7, 0xe6, 0x7f, 0xb3, 0xfc, 0xff, 0xcf, 0x27, 0xf5, 0x2f, 0x00, 0xe2,
    0xf9, 0x1f, 0x4a, 0x1c, 0x4e, 0x36, 0x5e, 0xff, 0x31, 0xff, 0xae, 0x7d, 0xcd, 0xfb, 0x65, 0xe3,
    0xa7, 0xff, 0xa7, 0x5c, 0xe7, 0xf2, 0xd7, 0x12, 0xa4, 0x80, 0x18, 0xbf, 0x49, 0xdf, 0x7f, 0x2c,
    0x28, 0x42, 0x45, 0xfe, 0xf4, 0x37, 0x9f, 0x3f, 0x42, 0x08, 0x21, 0x84, 0x10, 0x42, 0x08, 0x21,
    0x84, 0xfe, 0xbf, 0x6f, 0xb0, 0x39, 0xbc, 0x26, 0x00, 0x28, 0x00, 0x00,
};

static char g_out[16384];
static int code;

// One line of tosh, stderr with stdout: what a person types.
static void sh(const char *line) {
    int out[2];
    code = -1000;
    g_out[0] = '\0';
    if (pipe(out) != 0) return;
    int in = open("/dev/null", O_RDONLY);
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    char *argv[] = { "tosh", "-c", (char *)line, 0 };
    o.argv = argv;
    o.env = environ;
    o.stdin_fd = in;
    o.stdout_fd = out[1];
    o.stderr_fd = out[1];
    int pid = sys_spawn_opts("/bin/tosh", &o);
    close(out[1]);
    close(in);
    size_t n = 0;
    ssize_t r;
    while (n < sizeof g_out - 1 && (r = read(out[0], g_out + n, sizeof g_out - 1 - n)) > 0) n += (size_t)r;
    g_out[n] = '\0';
    close(out[0]);
    if (pid > 0) sys_waitpid(pid, &code);
}

#define CHECK(ok, what) utest_checkf((ok) != 0, "%s (exit %d, '%.400s')", what, code, g_out)
#define SAYS(s) (strstr(g_out, s) != 0)

static int put(const char *p, const void *b, size_t n, mode_t mode) {
    unlink(p);
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) return 0;
    int ok = write(fd, b, n) == (ssize_t)n;
    close(fd);
    return ok;
}

static int has(const char *p, const char *text) {
    char b[256];
    int fd = open(p, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, b, sizeof b - 1);
    close(fd);
    b[n > 0 ? n : 0] = '\0';
    return !strcmp(b, text);
}

static mode_t mode_of(const char *p) { struct stat st; return stat(p, &st) ? 0 : st.st_mode & 0777; }
static time_t date_of(const char *p) { struct stat st; return stat(p, &st) ? 0 : st.st_mtime; }
static int gone(const char *p) { struct stat st; return stat(p, &st) != 0; }

static int same(const char *a, const char *b) {
    char line[512];
    snprintf(line, sizeof line, "sum %s %s", a, b);
    sh(line);
    char *nl = strchr(g_out, '\n');
    size_t n = strcspn(g_out, " ");
    return code == 0 && nl && n > 4 && !strncmp(g_out, nl + 1, n + 1);
}

#define RAN  1709528767   // 2024-03-04 05:06:07 UTC
#define DEEP 1672628645   // 2023-01-02 03:04:05

// The first header of `tar` given another name -- and, with `type`, made a
// link to `link` -- and its checksum made right again.
static void patch(const char *tar, const char *name, int type, const char *link) {
    unsigned char h[512];
    int fd = open(tar, O_RDWR);
    if (fd < 0 || read(fd, h, 512) != 512) { utest_check(0, "a header to patch"); return; }
    memset(h, 0, 100);
    memcpy(h, name, strlen(name));
    if (type) { h[156] = (unsigned char)type; memcpy(h + 157, link, strlen(link) + 1); }
    memset(h + 148, ' ', 8);
    unsigned sum = 0;
    for (int i = 0; i < 512; i++) sum += h[i];
    snprintf((char *)h + 148, 8, "%06o", sum);
    lseek(fd, 0, SEEK_SET);
    write(fd, h, 512);
    close(fd);
}

static void gnu(void) {
    utest_check(put("gnu.tgz", GNU_TGZ, sizeof GNU_TGZ, 0644), "GNU tar's archive written");
    sh("tar tvf gnu.tgz");
    CHECK(code == 0 && SAYS("-rwxr-xr-x anna/anna") && SAYS("d/zlink link to d/priv") && SAYS("d/zsoft -> priv"),
          "tar tv lists GNU tar's archive: modes, owners, links");
    mkdir("g", 0755);
    sh("tar xf gnu.tgz -C g");
    CHECK(code == 1 && SAYS("d/zsoft: a symbolic link"), "tar x says what it cannot make, and exits 1");
    utest_check(mode_of("g/d/run") == 0755 && mode_of("g/d/priv") == 0640, "modes are kept");
    utest_check(date_of("g/d/run") == RAN && date_of("g/d/e") == DEEP && date_of("g/d") == DEEP,
                "dates are kept, a folder's too, though files were made in it");
    struct stat a, b;
    utest_check(!stat("g/d/priv", &a) && !stat("g/d/zlink", &b) && a.st_ino == b.st_ino && has("g/d/zlink", "secret\n"),
                "a hard link is one");
    sh("g/d/run");
    CHECK(code == 0 && !strcmp(g_out, "ran\n"), "an unpacked program runs");
    char deep[160] = "g/d/e/";
    memset(deep + 6, 'n', 120);
    utest_check(has(deep, "long\n"), "a name longer than a header holds");
    mkdir("s", 0755);
    sh("cat gnu.tgz | tar xvz -C s --strip-components=1 --exclude 'n*' --exclude zsoft");
    CHECK(code == 0 && !SAYS("nnn") && !SAYS("d/\n") && has("s/priv", "secret\n") && gone("s/d"),
          "from a pipe, --strip-components and --exclude");
    sh("tar xOf gnu.tgz d/priv");
    CHECK(code == 0 && !strcmp(g_out, "secret\n"), "-O of one member");
    sh("tar tf gnu.tgz d/e nope");
    CHECK(code == 1 && SAYS("d/e/\n") && !SAYS("d/run") && SAYS("nope: not in the archive"),
          "a folder's name takes what is in it; a missing one is said");
}

static void tar(void) {
    sh("tar czvf t.tgz g/d --exclude zsoft");
    CHECK(code == 0 && SAYS("g/d/run\n"), "tar czvf names what it takes");
    mkdir("r", 0755);
    sh("tar xzf t.tgz -C r");
    CHECK(code == 0 && mode_of("r/g/d/run") == 0755 && date_of("r/g/d/run") == RAN && date_of("r/g/d") == DEEP,
          "its own archive back, with modes and dates");
    utest_check(same("r/g/d/run", "g/d/run"), "...and bytes");
    sh("tar c g | gzip | gunzip | tar t | wc -l");
    int lines = atoi(g_out);
    sh("find g | wc -l");
    utest_checkf(lines > 5 && lines == atoi(g_out), "tar c through gzip and back lists every name (%d, %d)", lines, atoi(g_out));
    sh("tar cf self.tar . && tar tf self.tar");
    CHECK(code == 0 && SAYS("t.tgz") && !SAYS("self.tar"), "an archive does not take itself");
    sh("tar cf abs.tar /etc/passwd && tar tf abs.tar");
    CHECK(code == 0 && SAYS("leading '/'") && SAYS("\netc/passwd\n"), "a leading / is dropped, and said");
    put("g/d/priv", "changed\n", 8, 0600);
    sh("tar xkf t.tgz");
    CHECK(code == 0 && has("g/d/priv", "changed\n"), "-k keeps a file that exists");
    sh("tar xf t.tgz");
    CHECK(code == 0 && has("g/d/priv", "secret\n"), "...and without it the file is replaced");
    sh("tar cf none.tar nothere");
    CHECK(code == 1 && SAYS("nothere"), "a file that is not there is said");
    sh("tar cf empty.tar");
    CHECK(code == 2 && gone("empty.tar"), "an empty archive is not made");
    sh("tar xf t.tgz -C a -C b");
    CHECK(code == 2, "two -C are refused");
    sh("tar cx");
    CHECK(code == 2 && SAYS("one of -c, -x and -t"), "-c with -x is refused");
    put("bad.tar", "not a tar, only some words that are long enough to be read\n", 59, 0644);
    sh("tar tf bad.tar");
    CHECK(code == 1 && SAYS("bad.tar"), "a file that is no tar is refused");
    // "../out" as a member: no writer here makes one.
    put("up", "x", 1, 0644);
    sh("tar cf up.tar up");
    patch("up.tar", "../out", 0, 0);
    mkdir("z", 0755);
    sh("tar xf up.tar -C z");
    CHECK(code == 1 && SAYS("leaves the folder") && gone("out"), "a member that climbs out is refused");
    // A read-only folder gets its mode after what is in it.
    mkdir("ro", 0755);
    put("ro/f", "f\n", 2, 0644);
    chmod("ro", 0555);
    sh("tar cf ro.tar ro");
    chmod("ro", 0755);
    sh("rm -r ro && tar xf ro.tar");
    CHECK(code == 0 && mode_of("ro") == 0555 && has("ro/f", "f\n"), "a read-only folder, with its file");
    chmod("ro", 0755);
}

static void gz(void) {
    chmod("text", 0640);
    struct timespec ts[2] = { { RAN, 0 }, { RAN, 0 } };
    utimensat(AT_FDCWD, "text", ts, 0);
    sh("cp text keep && gzip -v text");
    CHECK(code == 0 && gone("text") && mode_of("text.gz") == 0640 && date_of("text.gz") == RAN,
          "gzip replaces the file, with its mode and date");
    sh("gzip -l text.gz");
    CHECK(code == 0 && SAYS("120000") && SAYS("text.gz"), "gzip -l gives the size inside");
    struct stat six, nine, one;
    stat("text.gz", &six);
    sh("gzip -9 -c keep > k9.gz; gzip -1c keep > k1.gz; gunzip -t k9.gz k1.gz");
    stat("k9.gz", &nine);
    stat("k1.gz", &one);
    CHECK(code == 0 && nine.st_size <= six.st_size && six.st_size < one.st_size && one.st_size < 60000,
          "-9 is no bigger than the default, and -1 bigger");
    sh("gunzip text.gz");
    CHECK(code == 0 && gone("text.gz") && mode_of("text") == 0640 && date_of("text") == RAN, "gunzip puts it back");
    utest_check(same("text", "keep"), "...the same bytes");
    sh("gzip -k text; gunzip text.gz");
    CHECK(code == 1 && SAYS("exists") && !gone("text.gz"), "a file that exists is not replaced unasked");
    sh("gunzip -f text.gz");
    CHECK(code == 0 && gone("text.gz"), "...and -f replaces it");
    sh("echo one | gzip > two.gz; echo two | gzip >> two.gz; gunzip -c two.gz");
    CHECK(code == 0 && !strcmp(g_out, "one\ntwo\n"), "two gzip files in one are both read");
    sh("gzip -c /dev/null | gunzip | wc -c");
    CHECK(code == 0 && atoi(g_out) == 0, "nothing, packed and unpacked");
    int fd = open("two.gz", O_RDWR);
    lseek(fd, 12, SEEK_SET);
    write(fd, "\xff\xff\xff", 3);
    close(fd);
    sh("gunzip two.gz");
    CHECK(code == 1 && !gone("two.gz") && gone("two") && gone("two.part"), "a damaged file is kept, and nothing made of it");
    sh("gzip g");
    CHECK(code == 1 && SAYS("folder"), "a folder is tar's");
}

static void zips(void) {
    sh("zip -r a g -q && unzip -l a");
    CHECK(code == 0 && !gone("a.zip") && SAYS("2024-03-04 05:06  g/d/run"), "zip -r, listed, .zip added to both names");
    sh("unzip a.zip -d u -q");
    CHECK(code == 0 && mode_of("u/g/d/run") == 0755 && date_of("u/g/d/run") == RAN,
          "unzip -d keeps modes and dates, to the second");
    sh("u/g/d/run");
    CHECK(code == 0 && !strcmp(g_out, "ran\n"), "an unzipped program runs");
    put("g/d/priv", "newer\n", 6, 0600);
    sh("zip a.zip g/d/priv text");
    CHECK(code == 0 && SAYS("updating: g/d/priv") && SAYS("adding: text"), "a zip that exists is added to");
    sh("unzip -p a g/d/priv");
    CHECK(code == 0 && !strcmp(g_out, "newer\n"), "...the new bytes are in it, once");
    sh("unzip -t a");
    CHECK(code == 0 && SAYS("no errors") && SAYS("g/d/run"), "...the others are still whole");
    sh("zip a.zip nothere");
    CHECK(code == 1 && SAYS("nothere"), "a file that is not there is said");
    sh("unzip -tq a");
    CHECK(code == 0 && SAYS("no errors"), "...and the archive is as it was");
    put("junk.zip", "these bytes are no archive at all\n", 34, 0644);
    sh("zip junk.zip text");
    CHECK(code == 1 && has("junk.zip", "these bytes are no archive at all\n") && gone("junk.zip.part"),
          "a file that is no zip is left alone");
    sh("unzip a.zip text");
    CHECK(code == 1 && SAYS("no terminal to ask on"), "with no terminal a file that exists is not replaced");
    put("text", "mine\n", 5, 0644);
    sh("unzip -n a.zip text");
    CHECK(code == 0 && has("text", "mine\n"), "-n keeps it");
    sh("unzip -o a.zip text");
    CHECK(code == 0 && same("text", "keep"), "-o replaces it");
    sh("mkdir j; unzip -j a.zip 'g/d/r*' -d j");
    CHECK(code == 0 && mode_of("j/run") == 0755 && gone("j/g"), "-j and a pattern");
    sh("zip -j b g/d/run r/g/d/run");
    CHECK(code == 1 && SAYS("name another file has") && gone("b.zip"), "two files for one name are refused");
    sh("zip b g");
    CHECK(code == 1 && SAYS("use -r"), "a folder wants -r");
    struct stat az;                      // the middle: text's packed bytes, most of it
    stat("a.zip", &az);
    int fd = open("a.zip", O_RDWR);
    lseek(fd, az.st_size / 2, SEEK_SET);
    write(fd, "\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff", 12);
    close(fd);
    sh("unzip -tq a.zip");
    CHECK(code == 1, "a damaged zip is found out");
}

// Spawns `argv` on `in` and `out` and gives its pid. By dup2, not the
// options: a terminal is inherited, never handed on (SYS_SPAWN).
static int start(char *const *argv, int in, int out) {
    char path[32];
    snprintf(path, sizeof path, "/bin/%s", argv[0]);
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.env = environ;
    o.pgid = PGID_NEW;
    int was0 = dup(0), was1 = dup(1);
    dup2(in, 0);
    dup2(out, 1);
    int pid = sys_spawn_opts(path, &o);
    dup2(was0, 0);
    dup2(was1, 1);
    close(was0);
    close(was1);
    return pid;
}

// unzip asks on a terminal: n keeps the first, then A replaces the rest.
static void asked(void) {
    int master, slave;
    if (sys_openpty(&master, &slave) < 0) { utest_check(0, "a pty"); return; }
    mkdir("k", 0755);
    put("k/a", "a new\n", 6, 0644);
    put("k/b", "b new\n", 6, 0644);
    put("k/c", "c new\n", 6, 0644);
    sh("cd k; zip -q abc a b c");
    put("k/a", "a mine\n", 7, 0644);
    put("k/b", "b mine\n", 7, 0644);
    put("k/c", "c mine\n", 7, 0644);
    char *argv[] = { "unzip", "k/abc.zip", "-d", "k", 0 };
    int pid = start(argv, slave, slave), c = -1, at = 0, n = 0;
    if (pid > 0) sys_tcsetpgrp(master, pid);
    sys_set_nonblock(master, 1);
    // Each question answered as it comes. x is no answer: b is asked about again.
    static const char *const ANSWER[] = { "n\n", "x\n", "A\n" };
    for (int t = 0; pid > 0 && t < 10000; t += 10) {
        ssize_t k = read(master, g_out + n, sizeof g_out - 1 - (size_t)n);
        if (k > 0) n += (int)k;
        g_out[n] = '\0';
        int asks = 0;
        for (const char *q = g_out; (q = strstr(q, "[N]one:")) != 0; q++) asks++;
        if (at < 3 && asks > at) { write(master, ANSWER[at], 2); at++; }
        if (sys_waitpid_check(pid, &c) == pid) break;
        sys_sleep_ms(10);
    }
    code = c;
    CHECK(code == 0 && SAYS("[A]ll") && has("k/a", "a mine\n") && has("k/b", "b new\n") && has("k/c", "c new\n"),
          "unzip asks: n keeps one, A replaces the rest");
    // Both ends stay open: closing the last master hangs up this program too.
}

// Ctrl+C with half a member written: the pipe is held here, so the member
// is half written for as long as it takes.
static void stopped(void) {
    int in[2], null = open("/dev/null", O_WRONLY);
    static unsigned char block[512 * 200];
    sh("head -c 90000 /dev/zero > half; tar cf half.tar half; rm half");
    int fd = open("half.tar", O_RDONLY);
    ssize_t n = read(fd, block, sizeof block);
    close(fd);
    signal(SIGPIPE, SIG_IGN);                   // tar may be gone before the rest is written
    if (pipe(in) != 0 || n < 90000) { utest_check(0, "half an archive"); return; }
    fcntl(in[1], F_SETFD, FD_CLOEXEC);          // or tar holds its own pipe open
    char *argv[] = { "tar", "x", 0 };
    int pid = start(argv, in[0], null);
    close(in[0]);
    write(in[1], block, 65536 + 512);           // the reader takes 64 KiB at a time
    for (int t = 0; t < 5000 && gone("half"); t += 10) sys_sleep_ms(10);
    int began = !gone("half");
    if (pid > 0) kill(pid, SIGINT);
    write(in[1], block + 65536 + 512, (size_t)n - 65536 - 512);
    close(in[1]);
    code = -1;
    if (pid > 0) sys_waitpid(pid, &code);
    g_out[0] = '\0';
    CHECK(began && code == 130 && gone("half.part") && gone("half"), "Ctrl+C in a member leaves nothing of it");
    close(null);
}

// What a careless one would lose, or not say.
static void careful(void) {
    sh("tar cf kept.tar text; tar cf kept.tar txet");
    CHECK(code == 1 && SAYS("nothing to put in it"), "a name mistyped makes no archive");
    sh("tar tf kept.tar");
    CHECK(code == 0 && !strcmp(g_out, "text\n"), "...and the one that was there is kept");
    mkdir("p", 0755);
    put("p/movie", "whole\n", 6, 0644);
    put("p/movie.part", "half\n", 5, 0644);
    sh("tar cf p.tar p/movie.part p/movie; cd p; zip -q ../p.zip movie.part movie");
    sh("tar xf p.tar");
    CHECK(code == 0 && has("p/movie.part", "half\n") && has("p/movie", "whole\n") && gone("p/movie.part2"),
          "tar replaces a file and leaves another's .part alone");
    sh("unzip -oq p.zip -d p");
    CHECK(code == 0 && has("p/movie.part", "half\n") && gone("p/movie.part2"), "...and so does unzip");
    mkdir("sec", 0700);
    put("sec/key", "key\n", 4, 0600);
    chmod("sec", 0700);
    sh("tar cf sec.tar sec/key sec; mkdir s2; tar xf sec.tar -C s2");
    CHECK(code == 0 && mode_of("s2/sec") == 0700, "a folder named after a file in it gets its mode");
    mkdir("um", 0755);
    umask(077);
    sh("tar xf gnu.tgz -C um");
    umask(022);
    utest_check(mode_of("um/d/run") == 0700 && mode_of("um/d/priv") == 0600 && mode_of("um/d") == 0700,
                "the umask holds for files and folders");
    sh("tar xf gnu.tgz -C g");
    struct stat a, b;
    utest_check(!stat("g/d/priv", &a) && !stat("g/d/zlink", &b) && a.st_ino == b.st_ino && gone("g/d/zlink.part"),
                "a hard link replaces the file at its name, and is one again");
    sh("tar cf ln.tar text");
    patch("ln.tar", "bin/run2", '1', "run");
    mkdir("ln", 0755);
    sh("tar xf ln.tar -C ln --strip-components=1");
    CHECK(code == 1 && SAYS("bin/run2"), "a link whose file is stripped away is said");
    sh("tar cf dev.tar /dev/null");
    CHECK(code == 1 && SAYS("not a file or a folder") && gone("dev.tar"), "a device is not stored as an empty file");
    sh("zip dev /dev/null");
    CHECK(code == 1 && SAYS("not a file or a folder") && gone("dev.zip"), "...by zip either");
    sh("gzip -l < k9.gz");
    CHECK(code == 0 && SAYS("120000") && !SAYS("steam"), "gzip -l of stdin gives the sizes, not the text");
}

int main(void) {
    utest_begin("archivecmd_test", "tar, gzip, gunzip, zip and unzip", UTEST_VERDICT_FILE);
    char dir[128];
    snprintf(dir, sizeof dir, "/var/tmp/archivecmd.%d", getpid());
    if (mkdir(dir, 0755) != 0 || chdir(dir) != 0) { utest_check(0, "a folder of its own"); return utest_end(); }
    // Prose of a kind: what the levels can differ on.
    char *text = malloc(120000);
    static const char *const W[] = { "steam ", "stove ", "bench ", "bucket ", "ladle ", "birch ", "the ", "a ", "warm ", "lake\n" };
    unsigned seed = 7;
    size_t n = 0;
    while (text && n < 120000) {
        seed = seed * 1103515245u + 12345u;
        const char *w = W[seed / 65536 % 10];
        for (; *w && n < 120000; w++) text[n++] = *w;
    }
    utest_check(text && put("text", text, n, 0644), "a text to pack");
    free(text);
    gnu();
    tar();
    gz();
    zips();
    careful();
    asked();
    stopped();
    chdir("/");
    char rm[160];
    snprintf(rm, sizeof rm, "rm -r %s", dir);
    sh(rm);
    return utest_end();
}
