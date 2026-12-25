// uescape -- see base/uescape.h.
#include "base/uescape.h"
#include <string.h>

static const char *entity(char c) {
    switch (c) {
    case '&':  return "&amp;";
    case '<':  return "&lt;";
    case '>':  return "&gt;";
    case '"':  return "&quot;";
    case '\'': return "&#39;";
    default:   return 0;
    }
}

int uescape_html(struct k_text *t, const char *s) {
    for (; *s; s++) {
        const char *e = entity(*s);
        if (!k_append_n(t, e ? e : s, e ? strlen(e) : 1)) return 0;
    }
    return 1;
}

static int unreserved(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '/' || c == '-' || c == '.' || c == '_' || c == '~';
}

int uescape_url(struct k_text *t, const char *path) {
    for (; *path; path++) {
        int ok = unreserved(*path) ? k_append_n(t, path, 1)
                                   : k_append(t, "%%%02X", (unsigned)(unsigned char)*path);
        if (!ok) return 0;
    }
    return 1;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

long uescape_url_decode(const char *s, size_t n, char *out, size_t cap) {
    size_t len = 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c == '%') {
            int hi = n - i > 2 ? hexval(s[i + 1]) : -1, lo = hi < 0 ? -1 : hexval(s[i + 2]);
            if (lo < 0) return -1;
            c = (char)(hi * 16 + lo);
            i += 2;
        }
        if (!c || len + 1 >= cap) return -1;
        out[len++] = c;
    }
    if (!cap) return -1;
    out[len] = '\0';
    return (long)len;
}
