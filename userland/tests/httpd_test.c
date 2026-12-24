// /bin/httpd -1 over a pipe: a folder's page lists every file, however long
// the names, its Content-Length is the page's, and it ends where it should.
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "rt/sys.h"
#include "base/utmppath.h"
#include "base/utest.h"

#define FILES 20
#define REPLY_MAX 65536

static char g_reply[REPLY_MAX + 1];

// One request to a one-shot httpd serving `root`; the reply's length.
static size_t get(const char *root, const char *path) {
    int in[2], out[2];
    char req[128];
    if (pipe(in) != 0 || pipe(out) != 0) return 0;
    int n = snprintf(req, sizeof req, "GET %s HTTP/1.0\r\n\r\n", path);
    write(in[1], req, (size_t)n);
    close(in[1]);
    char *const argv[] = { "httpd", "-1", (char *)root, 0 };
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.env = environ;
    o.stdin_fd = in[0];
    o.stdout_fd = out[1];
    int pid = sys_spawn_opts("/bin/httpd", &o);
    close(in[0]);
    close(out[1]);
    size_t len = 0;
    ssize_t r;
    while (len < REPLY_MAX && (r = read(out[0], g_reply + len, REPLY_MAX - len)) > 0) len += (size_t)r;
    close(out[0]);
    g_reply[len] = '\0';
    int code;
    if (pid > 0) sys_waitpid(pid, &code);
    return len;
}

// FILES files whose names are `n` bytes, in `dir`; or their removal.
static int files(const char *dir, int n, int make) {
    char path[512];
    int ok = 1;
    for (int i = 0; i < FILES; i++) {
        snprintf(path, sizeof path, "%s/%02d%0*d", dir, i, n - 2, 0);
        if (!make) { unlink(path); continue; }
        int fd = open(path, O_WRONLY | O_CREAT, 0644);
        if (fd < 0) ok = 0;
        else close(fd);
    }
    return ok;
}

int main(void) {
    utest_begin("httpd_test", "httpd: a folder's page", UTEST_VERDICT_FILE);
    char dir[96];
    strlcpy(dir, utest_path(TMP_VOLATILE, "httpd"), sizeof dir);
    mkdir(dir, 0755);
    // Lengths either side of where an 8 KiB page once overran: which one
    // overran depended on the folder's own path.
    static const int LEN[] = { 8, 220, 228, 236, 240, 244, 250 };
    static const char END[] = "</ul></body></html>\n";
    for (unsigned k = 0; k < sizeof LEN / sizeof LEN[0]; k++) {
        utest_checkf(files(dir, LEN[k], 1), "%d files with names of %d bytes", FILES, LEN[k]);
        size_t got = get(dir, "/");
        const char *body = strstr(g_reply, "\r\n\r\n"), *cl = strstr(g_reply, "Content-Length: ");
        size_t blen = body ? got - (size_t)(body + 4 - g_reply) : 0;
        int items = 0;
        for (const char *p = body; p && (p = strstr(p, "<li>")); p++) items++;
        utest_checkf(items == FILES, "names of %d: the page lists all %d files (%d)", LEN[k], FILES, items);
        utest_checkf(cl && strtoul(cl + 16, 0, 10) == blen, "names of %d: Content-Length is the body's %zu", LEN[k], blen);
        utest_checkf(blen > sizeof END && strlen(body + 4) == blen &&
                     !strcmp(body + 4 + blen - (sizeof END - 1), END),
                     "names of %d: no byte that is not the page's, and its end is there", LEN[k]);
        files(dir, LEN[k], 0);
    }
    rmdir(dir);
    return utest_end();
}
