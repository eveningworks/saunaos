// httpd -- serve files from this machine's own filesystem over HTTP.
//
// The other half of the network: `wget` proved SaunaOS can reach out,
// this proves something can reach IN. A browser on the host sees the
// OS's disk.
//
// TWO MODES. On its own it is one connection at a time -- accept, serve,
// close, accept again. Under `-1` it serves ONE connection already on fd
// 0 and fd 1 and exits, which is how an inetd service is written: run it
// as `inetd -p 80 /bin/httpd -1 /` and each client gets its own process.
// The serial mode stays because it is the readable one and needs nothing
// else running.
//
// `-1` MUST NOT PRINT TO STDOUT: fd 1 is the client, so the accept log
// would land in the middle of the response body.
//
// HTTP/1.0 AND `Connection: close`: the response ends when the socket
// does, so there is no keep-alive state and no chunked encoding. The
// request is read up to the blank line and only the request LINE is
// parsed -- headers are read and discarded, because nothing here varies
// on one.
#include <stdint.h>
#include "rt/sys.h"
#include "base/ulistdir.h"
#include "net_abi.h"
#define CMD_FAILS_TO_STDOUT   // `log -u`, not dmesg
#include "base/cmd.h"
#include "base/dirsort.h"
#include "base/uappend.h"
#include "base/uescape.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>

#define USAGE        "httpd [-p <port>] [-1] [<root>]"
#define DEFAULT_PORT 80
#define REQ_MAX      32768  // a request, headers and all: twice a 4096-byte path with every byte %XX
#define CHUNK        1024
#define ACCEPT_LOG   1
#define HTTPD_BACKLOG 8   // clients waiting while one is served (a browser opens several)

static const char *content_type(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (!strcmp(dot, ".txt") || !strcmp(dot, ".conf") || !strcmp(dot, ".md"))
        return "text/plain";
    if (!strcmp(dot, ".html") || !strcmp(dot, ".htm")) return "text/html";
    if (!strcmp(dot, ".qoi")) return "image/qoi";
    if (!strcmp(dot, ".jpg") || !strcmp(dot, ".jpeg")) return "image/jpeg";
    if (!strcmp(dot, ".png")) return "image/png";
    if (!strcmp(dot, ".bmp")) return "image/bmp";
    if (!strcmp(dot, ".gif")) return "image/gif";
    return "application/octet-stream";
}

static void write_all(int fd, const char *buf, int len) {
    for (int off = 0; off < len; ) {
        int64_t w = write(fd, buf + off, (size_t)(len - off));
        if (w <= 0) return;      // the client went away; the caller closes
        off += (int)w;
    }
}

static void say(int fd, const char *status, const char *type, long len) {
    char head[256];
    int n = snprintf(head, sizeof head,
                     "HTTP/1.0 %s\r\nServer: SaunaOS/httpd\r\nContent-Type: %s\r\n"
                     "Content-Length: %ld\r\nConnection: close\r\n\r\n",
                     status, type, len);
    write_all(fd, head, n);
}

static void serve_error(int fd, const char *status, const char *text) {
    char body[192];
    int n = snprintf(body, sizeof body,
                     "<html><body><h1>%s</h1><p>%s</p></body></html>\n", status, text);
    say(fd, status, "text/html", n);
    write_all(fd, body, n);
}

// A directory, as a page of links, built whole first: Content-Length has
// to precede it, and a length that disagrees with the body is worse than
// no length at all. `url` is the path as the client asked for it: the links
// are made of that, `path` having the served root in front.
static void serve_listing(int fd, const char *path, const char *url) {
    struct ulist_entry *ents = 0;
    int n = ulistdir(path, &ents);
    if (n < 0) { serve_error(fd, "404 Not Found", "No such directory."); return; }
    // SYS_LISTDIR returns the filesystem's walk order, which is not an
    // order -- and this index is read by a person in a browser.
    dirsort(ents, n, DIRSORT_NAME, 0);

    struct k_text t;
    uappend_grow(&t);
    while (url[1] == '/') url++;   // a link starting "//" names another machine
    k_append(&t, "<html><body><h1>");
    uescape_html(&t, url);
    k_append(&t, "</h1><ul>\n");
    const char *sep = url[strlen(url) - 1] == '/' ? "" : "/";
    for (int i = 0; i < n; i++) {
        k_append(&t, "<li><a href=\"");
        uescape_url(&t, url);
        k_append(&t, "%s", sep);
        uescape_url(&t, ents[i].name);
        k_append(&t, "\">");
        uescape_html(&t, ents[i].name);
        k_append(&t, "%s</a></li>\n", ents[i].is_dir ? "/" : "");
    }
    k_append(&t, "</ul></body></html>\n");
    free(ents);

    int len = (int)t.len;
    char *page = uappend_take(&t);
    if (!page) { serve_error(fd, "500 Internal Server Error", "Out of memory."); return; }
    say(fd, "200 OK", "text/html; charset=utf-8", len);
    write_all(fd, page, len);
    free(page);
}

static void serve_file(int fd, const char *path, const char *url) {
    struct sys_stat st;
    if (sys_stat(path, &st) < 0) {
        serve_error(fd, "404 Not Found", "No such file on this machine.");
        return;
    }
    if (st.is_dir) { serve_listing(fd, path, url); return; }

    int in = open(path, O_RDONLY);
    if (in < 0) { serve_error(fd, "403 Forbidden", "Cannot open that."); return; }

    say(fd, "200 OK", content_type(path), (long)st.size);
    static char chunk[CHUNK];
    for (;;) {
        int64_t got = read(in, chunk, sizeof chunk);
        if (got <= 0) break;
        write_all(fd, chunk, (int)got);
    }
    close(in);
}

// The path a request asks for, its %XX decoded and its query dropped, the
// caller's to free(). NULL: `*status` and `*why` are the answer, or
// `*status` is NULL for a client that left without asking.
//
// Everything up to the blank line is consumed (REQ_MAX of it) so the client
// is not left writing into a socket nobody is reading; only the request LINE
// is used.
static char *read_request(int fd, const char **status, const char **why) {
    struct k_text req;
    uappend_grow(&req);
    char chunk[CHUNK];
    *status = 0;
    while (req.len < REQ_MAX) {
        int64_t got = read(fd, chunk, sizeof chunk);
        if (got <= 0) break;
        if (memchr(chunk, 0, (size_t)got)) {
            uappend_free(&req);
            *status = "400 Bad Request"; *why = "That is not a request.";
            return 0;
        }
        if (!k_append_n(&req, chunk, (size_t)got)) break;   // out of memory
        if (strstr(req.s, "\r\n\r\n") || strstr(req.s, "\n\n")) break;
    }
    int full = req.len >= REQ_MAX;
    char *s = uappend_take(&req), *path = 0;
    if (!s) {
        *status = "500 Internal Server Error"; *why = "Out of memory.";
    } else if (full && !strchr(s, '\n')) {
        *status = "414 URI Too Long"; *why = "That path is too long.";
    } else if (*s && strncmp(s, "GET ", 4)) {
        *status = "400 Bad Request"; *why = "Only GET is served here.";
    } else if (*s) {
        // In place: decoding never lengthens, and the path starts 4 in.
        long n = uescape_url_decode(s + 4, strcspn(s + 4, " \r\n?#"), s, strlen(s) + 1);
        if (n > 0) path = s;
        else { *status = "400 Bad Request"; *why = "That path cannot be read."; }
    }
    if (!path) free(s);
    return path;
}

// `..` IS REFUSED RATHER THAN RESOLVED. This serves a subtree of a
// filesystem to anything that can reach the port, so a path escaping
// the root is the one input that must not work -- and refusing the
// component outright is checkable, where normalising and re-checking is
// the shape every directory-traversal bug has had.
static int path_is_safe(const char *p) {
    if (p[0] != '/') return 0;
    for (const char *s = p; *s; s++) {
        if (s[0] != '.' || s[1] != '.') continue;
        if ((s == p || s[-1] == '/') && (s[2] == '/' || s[2] == 0)) return 0;
    }
    return 1;
}

// The path as a URL has it: a decoded one may hold a newline or an escape
// sequence, and this goes to a terminal and a log.
static void log_request(const char *peer, const char *full) {
    struct k_text t;
    uappend_grow(&t);
    uescape_url(&t, full);
    char *s = uappend_take(&t);
    if (s) printf("httpd: %s GET %s\n", peer, s);
    free(s);
}

// One request, one response. `in` and `out` are the same socket in the
// serial mode and fds 0 and 1 under `-1`; keeping them apart is what
// makes the handler an ordinary filter rather than a socket program.
//
// `peer` is the client to name in the log line, or NULL for no line --
// which is what `-1` passes, because fd 1 there is the client.
static void serve_connection(int in, int out, const char *root, const char *peer) {
    const char *status, *why;
    char *url = read_request(in, &status, &why), *full = 0;
    if (!url) {
        if (status) serve_error(out, status, why);
        return;
    }
    if (!path_is_safe(url)) {
        serve_error(out, "403 Forbidden", "That path leaves the served root.");
        free(url);
        return;
    }
    int slash = root[strlen(root) - 1] == '/';
    if (asprintf(&full, "%s%s", root, slash ? url + 1 : url) < 0) {
        serve_error(out, "500 Internal Server Error", "Out of memory.");
        free(url);
        return;
    }
    if (peer) log_request(peer, full);
    serve_file(out, full, url);
    free(full);
    free(url);
}

int main(int argc, char **argv) {
    int port = DEFAULT_PORT, oneshot = 0;
    const char *root = "/";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-1")) oneshot = 1;
        else if (argv[i][0] == '-') { cmd_usage(USAGE); return 1; }
        else root = argv[i];
    }
    if (port <= 0 || port > 65535) { cmd_usage(USAGE); return 1; }

    // Already connected: the socket is fd 0 and fd 1, nothing to bind,
    // and the exit is what closes the connection.
    if (oneshot) { serve_connection(0, 1, root, 0); return 0; }

    int lis = sys_socket(NET_ABI_AF_INET, NET_ABI_SOCK_STREAM, NET_ABI_IPPROTO_TCP);
    if (lis < 0) { cmd_fail("httpd", "socket"); return 1; }
    if (sys_bind(lis, 0, (uint16_t)port, 0) < 0) { cmd_fail("httpd", "bind"); return 1; }
    if (sys_listen(lis, HTTPD_BACKLOG) < 0) { cmd_fail("httpd", "listen"); return 1; }

    printf("httpd: serving %s on port %d -- Ctrl-C to stop\n", root, port);

    for (;;) {
        uint32_t peer = 0;
        uint16_t peer_port = 0;
        int c = sys_accept(lis, &peer, &peer_port, 0);
        if (c < 0) {
            if (sys_errno() == EINTR) break;      // Ctrl-C: stop serving
            cmd_fail("httpd", "accept");
            break;
        }

        // ONE LINE PER REQUEST, and that is a budget rather than a
        // preference: fd 1 here is the console, whose sink is a serial
        // port with a finite buffer, and a reader that is not draining
        // it stalls the whole guest. A second line per connection cost
        // this server a quarter of the requests it could answer before
        // an undrained harness wedged it.
        char peerbuf[32];
        snprintf(peerbuf, sizeof peerbuf, "%u.%u.%u.%u:%u",
                 (peer >> 24) & 0xFF, (peer >> 16) & 0xFF,
                 (peer >> 8) & 0xFF, peer & 0xFF, peer_port);
        serve_connection(c, c, root, ACCEPT_LOG ? peerbuf : 0);
        close(c);
    }

    close(lis);
    return 0;
}
