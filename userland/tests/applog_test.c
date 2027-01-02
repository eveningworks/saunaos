// A service's stdout reaching the application log, tagged with its name.
//
// THE POINT IS THAT IT IS A DIFFERENT PROCESS. The KTESTs beside
// kernel/lib/applog.c cover the ring -- what a write stores, what ages
// out, what the fact reports. None of that touches the half this exists
// for: that `SPAWN_FD_LOG` in a spawn makes the CHILD's fd 1 land in the
// ring, tagged with the child's own name and not the parent's.
//
// The control is the second spawn. A test that only checks the log
// contains the child's output would pass just as well if every write in
// the system went there, so the same program is run again with an
// ordinary stdout and its marker must be ABSENT.
//
// The same pair for fd 2 (SPAWN_STDERR): the child is this program
// again, run with `--stderr <marker>`. Its other child modes are what a
// service does: `--killed` prints a line and dies with no exit(),
// `--lines` and `--long` hand the log one write bigger than a record.
//
// Prints one line per check and exits with the number of failures.
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "rt/sys.h"
#include "base/ulogset.h"
#include "base/utest.h"
#include "query_abi.h"
#include "applog.h"

// Two markers, distinct per run: the log is persistent and a marker
// reused across runs would let a record from a PREVIOUS boot satisfy
// this run's assertion.
static char g_logged[64];
static char g_console[64];

static char g_err_logged[64];
static char g_err_kept[64];

// `prog` run with its fd 2 at `stderr_fd`: its status, -1 if it did not start.
static int run_err_of(const char *prog, const char *args, int stderr_fd) {
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.args = args;
    o.stderr_fd = stderr_fd;
    int pid = sys_spawn_opts(prog, &o);
    if (pid <= 0) return -1;
    int status = 0;
    sys_waitpid(pid, &status);
    return status;
}

// This program again, as the child that writes to fd 2 -- with its fd 2
// named in the spawn (SPAWN_STDERR) or left inherited (-1).
static int run_err(const char *text, int stderr_fd) {
    char args[96];
    snprintf(args, sizeof args, "--stderr %s", text);
    return run_err_of("/tests/applog_test", args, stderr_fd);
}

static int run(const char *prog, const char *text, int stdout_fd) {
    int pid = sys_spawn(prog, text, stdout_fd);
    if (pid <= 0) return -1;
    int status = 0;
    sys_waitpid(pid, &status);
    return status;
}

// Walks the ring from the oldest record still held. Returns the tag it
// was found under, or NULL.
static const char *find(const char *text, char *tag_out, unsigned cap) {
    struct query_applog q;
    for (unsigned i = 0; ; i++) {
        if (sys_query_record(QUERY_APPLOG, i, &q, sizeof q) <= 0) return 0;
        if (strcmp(q.text, text) == 0) {
            snprintf(tag_out, cap, "%s", q.tag);
            return tag_out;
        }
    }
}

#define LINES    12     // in one write, past APPLOG_TEXT_MAX together
#define LONG_LEN 500    // one line, past two records

static int child(const char *mode, const char *marker) {
    if (strcmp(mode, "--stderr") == 0) {
        sys_write(2, marker, strlen(marker));
    } else if (strcmp(mode, "--killed") == 0) {
        printf("%s\n", marker);
        kill(getpid(), SIGKILL);
    } else if (strcmp(mode, "--lines") == 0) {
        char buf[LINES * 80];
        size_t n = 0;
        for (int i = 0; i < LINES; i++)
            n += (size_t)snprintf(buf + n, sizeof buf - n, "%s-%d\n", marker, i); // unbounded-ok: LINES * 80 holds LINES markers of at most 64
        sys_write(1, buf, n);
    } else if (strcmp(mode, "--long") == 0) {
        char buf[LONG_LEN + 1];
        memset(buf, 'x', LONG_LEN);
        memcpy(buf, marker, strlen(marker));
        buf[LONG_LEN] = '\n';
        sys_write(1, buf, sizeof buf);
    }
    return 0;
}

static int run_mode(const char *mode, const char *marker, int stdout_fd) {
    char args[96];
    snprintf(args, sizeof args, "%s %s", mode, marker);
    return run("/tests/applog_test", args, stdout_fd);
}

// The length of the line that starts with `marker`, its fragments joined.
static int joined_len(const char *marker) {
    struct query_applog q;
    int len = -1;
    for (unsigned i = 0; sys_query_record(QUERY_APPLOG, i, &q, sizeof q) > 0; i++) {
        if (len < 0 && strncmp(q.text, marker, strlen(marker)) == 0) len = 0;
        else if (len < 0 || strcmp(q.tag, "applog_test") != 0) continue;
        len += q.len;
        if (q.eol) return len;
    }
    return len;
}

// How much of the long line logd's file holds, its pieces added up. logd
// drains once a second, so a short answer is asked again.
static int filed_len(const char *marker) {
    int got = 0;
    for (int tries = 0; tries < 100 && got < LONG_LEN; tries++) {
        if (tries) sys_sleep_ms(100);
        got = 0;
        FILE *f = fopen("/var/log/saunaos.log", "r");
        if (!f) return -1;
        char line[640];
        while (fgets(line, sizeof line, f)) {
            const char *t = strncmp(line, "[applog_test] [", 15) == 0 ? strchr(line + 15, ' ') : 0;
            if (t && (got ? t[1] == 'x' : strncmp(t + 1, marker, strlen(marker)) == 0))
                got += (int)strcspn(t + 1, "\n");
        }
        fclose(f);
    }
    return got;
}

// The Log Viewer's reading: the long line once, cut, and its rest not
// taken for lines of their own.
static int viewed_once(const char *marker) {
    static struct ulog_line lines[128];
    static int view[128];
    struct ulogset s;
    ulogset_init(&s, lines, view, 128);
    ulogset_read_applog(&s);
    int whole = 0, rest = 0;
    for (int i = 0; i < s.count; i++) {
        whole += strncmp(s.lines[i].text, marker, strlen(marker)) == 0;
        rest += s.lines[i].text[0] == 'x';
    }
    return whole == 1 && rest == 0;
}

static void check_service_output(unsigned long long stamp) {
    char mark[64], text[80], tag[APPLOG_TAG_MAX];

    snprintf(mark, sizeof mark, "applog-killed-%llu", stamp);
    run_mode("--killed", mark, SPAWN_FD_LOG);
    utest_check(find(mark, tag, sizeof tag) != 0,
                "a line printed before a SIGKILL is in the log");

    // THE CONTROL: on a pipe the same line stays in the buffer and dies
    // with the process, so the log is what made the difference.
    int p[2];
    if (sys_pipe(p) == 0) {
        run_mode("--killed", mark, p[1]);
        sys_close(p[1]);
        utest_check(sys_read(p[0], text, sizeof text) == 0,
                    "on a pipe the same program is still fully buffered");
        sys_close(p[0]);
    } else {
        utest_check(0, "could not make a pipe");
    }

    snprintf(mark, sizeof mark, "applog-lines-%llu", stamp);
    run_mode("--lines", mark, SPAWN_FD_LOG);
    int got = 0;
    for (int i = 0; i < LINES; i++) {
        snprintf(text, sizeof text, "%s-%d", mark, i);
        got += find(text, tag, sizeof tag) != 0;
    }
    if (got != LINES) printf("applog_test: %d of %d lines\n", got, LINES);
    utest_check(got == LINES, "every line of one big write is a record");

    snprintf(mark, sizeof mark, "applog-long-%llu", stamp);
    run_mode("--long", mark, SPAWN_FD_LOG);
    int len = joined_len(mark);
    if (len != LONG_LEN) printf("applog_test: %d of %d bytes\n", len, LONG_LEN);
    utest_check(len == LONG_LEN, "a line longer than a record arrives whole");
    utest_check(viewed_once(mark), "the Log Viewer shows it as one line");
    len = filed_len(mark);
    if (len != LONG_LEN) printf("applog_test: %d of %d bytes filed\n", len, LONG_LEN);
    utest_check(len == LONG_LEN, "logd files all of it");
}

int main(int argc, char **argv) {
    if (argc == 3 && strncmp(argv[1], "--", 2) == 0) {
        return child(argv[1], argv[2]);
    }
    utest_begin("applog_test", "a spawned child's stdout, tagged",
                UTEST_VERDICT_FILE);

    unsigned long long stamp = sys_monotonic_ns();
    snprintf(g_logged, sizeof g_logged, "applog-logged-%llu", stamp);
    snprintf(g_console, sizeof g_console, "applog-console-%llu", stamp);
    snprintf(g_err_logged, sizeof g_err_logged, "applog-stderr-%llu", stamp);
    snprintf(g_err_kept, sizeof g_err_kept, "applog-stderr-kept-%llu", stamp);

    utest_check(run("/bin/echo", g_logged, SPAWN_FD_LOG) == 0,
                "a child spawned onto the log runs and exits");
    utest_check(run("/bin/echo", g_console, -1) == 0,
                "the same child spawned onto the console runs and exits");

    char tag[APPLOG_TAG_MAX];
    const char *found = find(g_logged, tag, sizeof tag);
    utest_check(found != 0, "what it printed is in the application log");
    // The tag is the CHILD's name. This process is applog_test, so a tag
    // of "echo" is the only thing that proves the kernel took it from
    // the writer rather than from whoever asked for the spawn.
    utest_check(found && strcmp(found, "echo") == 0,
                "the record is tagged with the child's own name");

    char other[APPLOG_TAG_MAX];
    utest_check(find(g_console, other, sizeof other) == 0,
                "a child with an ordinary stdout leaves no record");

    // STDERR, NAMED IN THE SPAWN (SPAWN_STDERR). The control is the same
    // child with fd 2 left inherited, whose marker must NOT be logged --
    // otherwise a kernel ignoring the field would pass.
    char etag[APPLOG_TAG_MAX];
    utest_check(run_err(g_err_logged, SPAWN_FD_LOG) == 0,
                "a child spawned with its stderr on the log runs and exits");
    utest_check(find(g_err_logged, etag, sizeof etag) != 0,
                "what it wrote to fd 2 is in the application log");
    utest_check(run_err(g_err_kept, -1) == 0 &&
                find(g_err_kept, etag, sizeof etag) == 0,
                "a child with an inherited stderr leaves no record");

    // A LINE BUILT FROM SEVERAL WRITES. cmd_fail_err() sends several to
    // fd 2, so `cat` on a missing file is the natural fixture -- and the
    // records it leaves are what logd has to join back into one line.
    // Asserted on the RING rather than on the file, because logd's poll
    // is a second away and this test must not wait on it.
    uint64_t before = 0;
    struct query_applog q;
    if (sys_query_record(QUERY_APPLOG, 0, &q, sizeof q) > 0) before = q.total;
    run_err_of("/bin/cat", "/no/such/file/applog-probe", SPAWN_FD_LOG);

    int frags = 0, ended = 0;
    for (unsigned i = 0; ; i++) {
        if (sys_query_record(QUERY_APPLOG, i, &q, sizeof q) <= 0) break;
        if (q.seq <= before || strcmp(q.tag, "cat") != 0) continue;
        frags++;
        if (q.eol) ended++;
    }
    utest_check(frags > 1, "a message built from several writes is several records");
    utest_check(ended == 1, "exactly one of them says it ended the line");

    check_service_output(stamp);

    return utest_end();
}
