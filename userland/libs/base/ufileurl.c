// ufileurl -- see base/ufileurl.h.
#include "base/ufileurl.h"
#include "base/uescape.h"
#include <string.h>
#include <strings.h>

int ufileurl_to_path(const char *url, char *out, size_t cap) {
    if (strncasecmp(url, "file:", 5) != 0) return -1;
    const char *p = url + 5;
    if (!strncmp(p, "//", 2)) {
        p += 2;
        // The authority: empty or "localhost" is this machine, anything
        // else a remote host, which a local read must not pretend to be.
        const char *slash = strchr(p, '/');
        size_t hl = slash ? (size_t)(slash - p) : strlen(p);
        if (hl && !(hl == 9 && !strncasecmp(p, "localhost", 9))) return -1;
        p += hl;
    }
    if (*p != '/') return -1;
    return uescape_url_decode(p, strcspn(p, "?#"), out, cap) < 0 ? -1 : 0;
}

const char *ufileurl_mime(const char *path) {
    static const struct { const char *ext, *type; } T[] = {
        { "html", "text/html" }, { "htm", "text/html" }, { "xhtml", "application/xhtml+xml" },
        { "css", "text/css" }, { "js", "application/javascript" },
        { "png", "image/png" }, { "jpg", "image/jpeg" }, { "jpeg", "image/jpeg" },
        { "gif", "image/gif" }, { "bmp", "image/bmp" }, { "ico", "image/x-icon" },
        { "svg", "image/svg+xml" }, { "qoi", "image/qoi" },
        { "txt", "text/plain" }, { "md", "text/plain" }, { "conf", "text/plain" },
    };
    const char *dot = strrchr(path, '.'), *slash = strrchr(path, '/');
    if (dot && (!slash || dot > slash))
        for (size_t i = 0; i < sizeof T / sizeof T[0]; i++)
            if (!strcasecmp(dot + 1, T[i].ext)) return T[i].type;
    return "text/plain";
}
