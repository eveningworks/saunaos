// sed, expr, od, grep and tput as scripts use them: /tests/scripttools.cases
// holds one script per `#### NAME`, then `---- STATUS` and the output it must
// give. The answers are GNU's: tools/hostchecks/scripttools_hostcheck.py wrote
// them there and asks GNU again on the host. What this adds is the tools as
// they ship, under /bin/sh, on this machine's files, pipes and libc.
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "base/ufile.h"
#include "base/utest.h"
#include "base/utmppath.h"
#include "rt/sys.h"

#define CASES "/tests/scripttools.cases"
#define MARK  "#### "
#define ANSWER "\n---- "

static char g_dir[256];

// The file, with a NUL after it; free() it.
static char *whole(const char *path, size_t *n) {
    uint8_t *b;
    if (ufile_slurp(path, 0, &b, n) != UFILE_OK) return 0;
    char *text = realloc(b, *n + 1);
    if (text) text[*n] = '\0';
    else free(b);
    return text;
}

static void remove_tree(const char *path) {
    DIR *d = opendir(path);
    if (!d) { unlink(path); return; }
    for (struct dirent *e; (e = readdir(d)) != 0;) {
        char p[512];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(p, sizeof p, "%s/%s", path, e->d_name);
        remove_tree(p);
    }
    closedir(d);
    rmdir(path);
}

static int put(const char *path, const char *text, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int ok = fd >= 0 && write(fd, text, n) == (ssize_t)n;
    if (fd >= 0) close(fd);
    return ok;
}

// Runs ../case.sh in a new empty folder: its status, its output in `*out`.
static int run(char **out) {
    char work[300], result[300];
    snprintf(work, sizeof work, "%s/w", g_dir);
    snprintf(result, sizeof result, "%s/out", g_dir);
    remove_tree(work);
    mkdir(work, 0755);
    int pid = fork(), code = -1;
    if (pid == 0) {
        int o = open(result, O_WRONLY | O_CREAT | O_TRUNC, 0644), nul = open("/dev/null", O_RDWR);
        dup2(nul, 0);
        dup2(o, 1);
        dup2(nul, 2);
        for (int i = 3; i < 16; i++) close(i);
        if (chdir(work) != 0) _exit(125);
        unsetenv("TERM");
        execl("/bin/sh", "sh", "../case.sh", (char *)0);
        _exit(126);
    }
    if (pid > 0) sys_waitpid(pid, &code);
    size_t n;
    *out = whole(result, &n);
    return code;
}

int main(int argc, char **argv) {
    utest_begin("scripttools_test", "sed, expr, od, grep and tput, against GNU's answers", UTEST_VERDICT_FILE);
    size_t size;
    char *all = whole(CASES, &size);
    snprintf(g_dir, sizeof g_dir, "%s", utest_path(TMP_VOLATILE, "scripttools.d"));
    remove_tree(g_dir);
    mkdir(g_dir, 0755);
    char script[300];
    snprintf(script, sizeof script, "%s/case.sh", g_dir);
    int cases = 0;
    for (char *at = all ? strstr(all, "\n" MARK) : 0; at;) {
        char *name = at + 1 + strlen(MARK), *body = strchr(name, '\n');
        if (!body) break;
        *body++ = '\0';
        char *next = strstr(body, "\n" MARK), *answer = strstr(body, ANSWER);
        if (!answer) break;
        char *end = next ? next + 1 : all + size, *want = strchr(answer + strlen(ANSWER), '\n');
        want = want ? want + 1 : end;
        // A second word on the command line runs that case alone.
        if (argc < 2 || !strcmp(argv[1], name)) {
            put(script, body, (size_t)(answer + 1 - body));
            char *got;
            int status = run(&got), expected = atoi(answer + strlen(ANSWER));
            size_t n = (size_t)(end - want), i = 0;
            int same = got && strlen(got) == n && !memcmp(got, want, n);
            // The line they part at, for the report.
            size_t line = 0;
            while (got && i < n && got[i] && got[i] == want[i]) if (got[i++] == '\n') line = i;
            utest_checkf(same && status == expected, "%s (%d '%.*s', GNU %d '%.*s')", name, status,
                         same || !got ? 0 : (int)strcspn(got + line, "\n"), same || !got ? "" : got + line, expected,
                         same ? 0 : (int)strcspn(want + line, "\n"), same ? "" : want + line);
            free(got);
            cases++;
        }
        at = next;
    }
    utest_checkf(cases >= (argc < 2 ? 30 : 1), "the cases were there to run (%d in " CASES ")", cases);
    remove_tree(g_dir);
    free(all);
    return utest_end();
}
