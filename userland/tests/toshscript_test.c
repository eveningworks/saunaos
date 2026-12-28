// Scripts, in tosh and in dash: /tests/toshscript.cases holds one per
// `#### NAME`, each run as a file by both shells in an empty folder of its
// own, and the output and the status must match. dash is the oracle --
// POSIX's shell, written by somebody else -- so nothing here says what the
// right answer is, only that there is one.
//
// tools/hostchecks/tosh_hostcheck.py runs the same file on the host, where
// a sanitizer watches; this is the two shells as they ship, on this
// kernel's spawn, fork, pipes and signals.
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "base/utest.h"
#include "base/utmppath.h"
#include "rt/sys.h"

#define CASES "/tests/toshscript.cases"
#define MARK  "#### "

static char g_dir[256];

static char *slurp(const char *path) {
    struct stat st;
    int fd = open(path, O_RDONLY);
    if (fd < 0 || fstat(fd, &st) != 0) { if (fd >= 0) close(fd); return 0; }
    char *b = malloc((size_t)st.st_size + 1);
    size_t n = 0;
    for (ssize_t got; b && n < (size_t)st.st_size && (got = read(fd, b + n, (size_t)st.st_size - n)) > 0;) n += (size_t)got;
    if (b) b[n] = '\0';
    close(fd);
    return b;
}

static void remove_tree(const char *path) {
    DIR *d = opendir(path);
    if (d) {
        for (struct dirent *e; (e = readdir(d)) != 0;) {
            char p[512];
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            snprintf(p, sizeof p, "%s/%s", path, e->d_name);
            remove_tree(p);
        }
        closedir(d);
        rmdir(path);
    } else {
        unlink(path);
    }
}

// Runs ../case.sh with `shell` in a new empty folder: its status, its
// output in `*out`.
static int run_in(const char *shell, char **out) {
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
        setenv("HOME", "/", 1);
        execl(shell, shell, "../case.sh", "one", "two  words", "three", (char *)0);
        _exit(126);
    }
    if (pid > 0) sys_waitpid(pid, &code);
    *out = slurp(result);
    return code;
}

// The first line two outputs differ in, for the report.
static void first_difference(const char *a, const char *b, char *la, char *lb, size_t cap) {
    while (*a && *a == *b) { a++; b++; }
    snprintf(la, cap, "%.*s", (int)strcspn(a, "\n"), a);
    snprintf(lb, cap, "%.*s", (int)strcspn(b, "\n"), b);
}

int main(int argc, char **argv) {
    utest_begin("toshscript_test", "scripts, the same in tosh and in dash", UTEST_VERDICT_FILE);
    char *all = slurp(CASES);
    snprintf(g_dir, sizeof g_dir, "%s", utest_path(TMP_VOLATILE, "toshscript.d"));
    remove_tree(g_dir);
    mkdir(g_dir, 0755);
    char script[300];
    snprintf(script, sizeof script, "%s/case.sh", g_dir);
    int cases = 0;
    for (char *at = all ? strstr(all, "\n" MARK) : 0; at;) {
        char *name = at + 1 + strlen(MARK), *body = strchr(name, '\n');
        if (!body) break;
        *body++ = '\0';
        char *next = strstr(body, "\n" MARK);
        // A second word on the command line runs that case alone.
        if (argc < 2 || !strcmp(argv[1], name)) {
            int fd = open(script, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            write(fd, body, next ? (size_t)(next + 1 - body) : strlen(body));
            close(fd);
            char *ours, *theirs, a[100] = "", b[100] = "";
            int dash = run_in("/bin/dash", &theirs), tosh = run_in("/bin/tosh", &ours);
            int same = ours && theirs && tosh == dash && !strcmp(ours, theirs);
            if (!same && ours && theirs) first_difference(ours, theirs, a, b, sizeof a);
            utest_checkf(same, "%s (tosh: %d '%s', dash: %d '%s')", name, tosh, a, dash, b);
            free(ours);
            free(theirs);
            cases++;
        }
        at = next;
    }
    utest_checkf(cases >= (argc < 2 ? 60 : 1), "the cases were there to run (%d in " CASES ")", cases);
    remove_tree(g_dir);
    free(all);
    return utest_end();
}
