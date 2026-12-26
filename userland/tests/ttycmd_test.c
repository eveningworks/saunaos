// Commands that talk to a person, on a pty: less's `/` find, read as the
// BYTES it paints -- a match is `ESC[7m` around exactly the matched text
// -- and `cp -i`'s question.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "rt/sys.h"
#include "tty_abi.h"
#include "signal_abi.h"
#include "base/utmppath.h"
#include "base/utest.h"

static char acc[128 * 1024];
static int  len, mark;
static int  g_master = -1, g_slave = -1;

static void drain(void) {
    for (;;) {
        if (len > (int)sizeof acc - 8192) { memmove(acc, acc + mark, (size_t)(len - mark)); len -= mark; mark = 0; }
        int n = (int)sys_read(g_master, acc + len, sizeof acc - 1 - (size_t)len);
        if (n <= 0) return;
        len += n;
        acc[len] = '\0';
    }
}

// Is `want` painted since the last key?
static int shows(const char *want, int ms) {
    for (int t = 0; t <= ms; t += 20) {
        drain();
        if (strstr(acc + mark, want)) return 1;
        sys_sleep_ms(20);
    }
    return 0;
}

static void key(const char *k) {
    drain();
    mark = len;
    sys_write(g_master, k, strlen(k));
}

static int start(char *const *argv, const char *path) {
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.env = environ;
    o.pgid = PGID_NEW;
    o.flags |= SPAWN_FOREGROUND;   // in front from its first read: a tcsetpgrp after the spawn lost that race
    int in = sys_dup(0), out = sys_dup(1);
    sys_dup2(g_slave, 0);
    sys_dup2(g_slave, 1);
    int pid = sys_spawn_opts(path, &o);
    sys_dup2(in, 0);  sys_close(in);
    sys_dup2(out, 1); sys_close(out);
    return pid;
}

static int ended(int pid) {
    for (int t = 0; t < 5000; t += 20) {
        int c = -1;
        drain();
        if (sys_waitpid_check(pid, &c) == pid) return c;
        sys_sleep_ms(20);
    }
    sys_kill(pid, SIGKILL);
    int c;
    sys_waitpid(pid, &c);
    return -1000;
}

#define ON  "\x1b[7m"
#define OFF "\x1b[27m"
#define A(...) ((char *const[]){ __VA_ARGS__, 0 })

static void less(const char *file) {
    // 200 lines: "error" on 50, 120 (twice) and 199, with a colour change
    // inside the one on 120, and an "ä" on 10.
    FILE *f = fopen(file, "w");
    for (int i = 1; i <= 200; i++) {
        if (i == 50) fputs("line 50: error one\n", f);
        else if (i == 120) fputs("line 120: er\x1b[0mror two error\n", f);
        else if (i == 199) fputs("line 199: error last\n", f);
        else if (i == 10) fputs("line 10: h\xc3\xa4n\n", f);
        else fprintf(f, "line %d: fine\n", i);
    }
    fclose(f);
    int pid = start(A("less", (char *)file), "/bin/less");
    utest_check(shows("/ find", 5000), "less shows its keys, find among them");
    key("/");
    key("err");
    utest_check(shows(ON "/err", 3000), "`/` opens a prompt on the status line, showing what is typed");
    key("or\n");
    utest_check(shows("line 50: " ON "error" OFF " one", 3000), "Enter marks the match in reverse video");
    utest_check(shows("50-", 1000) && shows("/error  1 of 4", 1000), "...at the top of the page, and counts it");
    utest_check(!strstr(acc + mark, ON "line"), "...and marks nothing else");
    key("n");
    utest_check(shows("/error  2 of 4", 3000), "n goes to the next");
    utest_check(shows("line 120: " ON "er\x1b[0m" ON "ror" OFF " two " ON "error" OFF, 1000),
                "...a match a colour change cuts in two stays marked");
    key("n");
    key("n");
    utest_check(shows("/error  4 of 4", 3000) && shows("(100%)", 1000), "...to the last, on the last page");
    key("n");
    utest_check(shows("/error  1 of 4", 3000), "...and round to the first");
    key("N");
    utest_check(shows("/error  4 of 4", 3000), "N goes back");
    key("g");
    key("n");
    utest_check(shows("/error  1 of 4", 3000), "after moving away, n looks on from the page shown");
    key("/zebra\n");
    utest_check(shows("Not found: zebra", 3000), "a pattern that is nowhere says so");
    key("/(\n");
    utest_check(shows("Bad pattern", 3000), "a broken pattern says so");
    key("/^line 1[0-9]:.*n$\n");
    utest_check(shows("1 of 1", 3000), "a regular expression, anchors and all");
    key("/h\xc3\xa4\n");
    utest_check(shows(ON "h\xc3\xa4" OFF, 3000), "a letter past ASCII is typed and found");
    key("/^line 10: h.\n");
    utest_check(shows(ON "line 10: h\xc3\xa4" OFF "n", 3000), "`.` marks the whole of a letter past ASCII");
    key("\x1b");
    utest_check(shows("/ find", 3000) && !strstr(acc + mark, ON "h\xc3\xa4"), "Esc stops marking");
    key("/q");
    sys_sleep_ms(200);
    key("\x7f");
    key("\x7f");
    utest_check(shows("/ find", 3000), "q in the prompt is a letter; Backspace past the start closes it");
    key("q");
    utest_check(ended(pid) == 0, "q quits");
}

static int holds(const char *p, const char *text) {
    char b[64];
    int fd = open(p, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, b, sizeof b);
    close(fd);
    return n == (ssize_t)strlen(text) && !memcmp(b, text, (size_t)n);
}

static void put(const char *p, const char *text) {
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { write(fd, text, strlen(text)); close(fd); }
}

static void ask(const char *how, const char *answer, const char *want) {
    put("from", "new");
    put("to", "old");
    mark = len;
    int pid = start(A("cp", (char *)how, "from", "to"), "/bin/cp");
    int asked = shows("replace 'to'?", 5000);
    if (asked) key(answer);
    int code = ended(pid);
    utest_checkf(asked && code == 0 && holds("to", want), "cp %s asks, and `%.1s` leaves '%s' (asked %d, exit %d)",
                 how, answer, want, asked, code);
}

int main(void) {
    utest_begin("ttycmd_test", "less's find and cp -i, on a pty", UTEST_VERDICT_FILE);
    if (sys_openpty(&g_master, &g_slave) < 0 || sys_set_nonblock(g_master, 1) < 0) {
        utest_check(0, "a pty");
        return utest_end();
    }
    struct tty_winsize ws = { 25, 100 };
    sys_tcsetwinsz(g_master, &ws);
    char dir[128];
    snprintf(dir, sizeof dir, "%s", utest_path(TMP_VOLATILE, "ttycmd.d"));
    mkdir(dir, 0755);
    chdir(dir);
    less("text");
    ask("-i", "y\n", "new");
    ask("-i", "n\n", "old");
    ask("-ni", "y\n", "new");
    unlink("text");
    unlink("from");
    unlink("to");
    chdir("/");
    rmdir(dir);
    return utest_end();
}
