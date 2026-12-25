// /bin/httpd -1 over a pipe: a folder's page lists every file, however long
// the names, its Content-Length is the page's, and it ends where it should.
// Then names that are markup or mean something in a URL: none reaches the
// page as markup, and every link, followed, answers with its own file.
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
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

static void put(int fd, const char *s) {
    size_t left = strlen(s);
    ssize_t w;
    while (left && (w = write(fd, s, left)) > 0) { s += w; left -= (size_t)w; }
}

// One request to a one-shot httpd serving `root`; the reply's length.
static size_t get(const char *root, const char *path) {
    int in[2], out[2];
    g_reply[0] = '\0';
    if (pipe(in) != 0 || pipe(out) != 0) return 0;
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
    // Once it is there to read: a long request is more than a pipe holds.
    put(in[1], "GET ");
    put(in[1], path);
    put(in[1], " HTTP/1.0\r\n\r\n");
    close(in[1]);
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

static const char *const ODD[] = {
    "<img src=x onerror=alert(1)>", "\"><script>alert(1)<", "it's", "a&amp;b", "a#b", "a?b",
    "100%", "a%41b", "a:b", "two words", "a+b", "\xC3\xA4\xE2\x82\xAC", "line\nbreak",
};
#define ODDS (sizeof ODD / sizeof ODD[0])

static int status_is(const char *code) { return !strncmp(g_reply, "HTTP/1.0 ", 9) && !strncmp(g_reply + 9, code, 3); }

// A file named `name` in `dir`, holding its own name; or its removal.
static int odd_file(const char *dir, const char *name, int make) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (!make) return unlink(path) == 0;
    int fd = open(path, O_WRONLY | O_CREAT, 0644);
    if (fd < 0) return 0;
    int ok = write(fd, name, strlen(name)) == (ssize_t)strlen(name);
    close(fd);
    return ok;
}

// Follows every link of the page of `url`; how many answered with the text
// of a file not seen before.
static unsigned follow(const char *root, const char *url, const char *const *name, unsigned names) {
    static char page[REPLY_MAX + 1];
    unsigned found = 0, seen = 0;
    get(root, url);
    strlcpy(page, g_reply, sizeof page);
    for (char *p = page; (p = strstr(p, "href=\"")); ) {
        char *end = strchr(p += 6, '"');
        if (!end) break;
        *end = '\0';
        get(root, p);
        const char *body = strstr(g_reply, "\r\n\r\n");
        for (unsigned i = 0; body && status_is("200") && i < names; i++)
            if (!(seen & 1u << i) && !strcmp(body + 4, name[i])) { seen |= 1u << i; found++; break; }
        p = end + 1;
    }
    return found;
}

static void odd_names(const char *dir) {
    char sub[256], longname[256];
    snprintf(sub, sizeof sub, "%s/d <#%%>", dir);
    memset(longname, '#', 250);
    longname[250] = '\0';
    const char *const LONG[] = { longname };
    int made = mkdir(sub, 0755) == 0;
    for (unsigned i = 0; i < ODDS; i++) made &= odd_file(sub, ODD[i], 1);
    utest_checkf(made, "%u files with odd names, in a folder with one", (unsigned)ODDS);

    static const char URL[] = "/d%20%3C%23%25%3e";
    get(dir, URL);
    utest_check(status_is("200") && !strstr(g_reply, "<img") && !strstr(g_reply, "<script") && !strstr(g_reply, "d <#"),
                "no name is markup in the page");
    unsigned n = follow(dir, URL, ODD, ODDS);
    utest_checkf(n == ODDS, "every link opens its own file (%u of %u)", n, (unsigned)ODDS);
    for (unsigned i = 0; i < ODDS; i++) odd_file(sub, ODD[i], 0);

    utest_check(odd_file(sub, longname, 1) && follow(dir, URL, LONG, 1) == 1, "and one of 250 bytes, 750 in its link");
    odd_file(sub, longname, 0);
    rmdir(sub);

    odd_file(dir, "plain", 1);
    get(dir, "/plain?x=1");
    utest_check(status_is("200"), "a query is not part of the name");
    get(dir, "/%2e%2E/");
    utest_check(status_is("403"), "%2e%2e is .., and refused");
    get(dir, "/plain%00.txt");
    utest_check(status_is("400"), "%00 is refused");
    get(dir, "/plain%4");
    utest_check(status_is("400"), "half an escape is refused");
    odd_file(dir, "plain", 0);
}

// A request of `n` bytes' path, answered rather than cut short.
static void long_request(const char *dir, size_t n) {
    char *path = malloc(n + 1);
    if (!path) { utest_check(0, "memory for a long request"); return; }
    memset(path, 'a', n);
    path[0] = '/';
    path[n] = '\0';
    get(dir, path);
    utest_checkf(status_is("414"), "a path of %zu bytes is 414", n);
    free(path);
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
    odd_names(dir);
    signal(SIGPIPE, SIG_IGN);   // httpd stops reading a request that is too long
    long_request(dir, 40000);
    rmdir(dir);
    return utest_end();
}
