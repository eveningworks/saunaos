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

static const char C_LETTER[] = "abtnvfr\"\\", C_CHAR[] = "\a\b\t\n\v\f\r\"\\";

int uescape_name(struct k_text *t, const char *name) {
    int plain = *name != '\0';
    for (const char *p = name; *p; p++) if ((unsigned char)*p <= ' ' || *p == '"' || *p == '\\' || *p == 127) plain = 0;
    if (plain) return k_append(t, "%s", name);
    k_append_n(t, "\"", 1);
    for (; *name; name++) {
        const char *at = strchr(C_CHAR, *name);
        if (at) k_append(t, "\\%c", C_LETTER[at - C_CHAR]);
        else if ((unsigned char)*name < ' ' || *name == 127) k_append(t, "\\%03o", (unsigned)(unsigned char)*name);
        else k_append_n(t, name, 1);
    }
    return k_append_n(t, "\"", 1);
}

const char *uescape_name_read(struct k_text *t, const char *s, const char *stop) {
    if (*s != '"') {
        size_t n = strcspn(s, stop);
        k_append_n(t, s, n);
        return s + n;
    }
    for (s++; *s != '"'; s++) {
        if (!*s) return 0;
        char c = *s;
        if (c == '\\') {
            const char *at = *++s ? strchr(C_LETTER, *s) : 0;
            if (at) {
                c = C_CHAR[at - C_LETTER];
            } else {
                int v = 0, n = 0;
                while (n < 3 && s[n] >= '0' && s[n] <= '7') v = v * 8 + (s[n++] - '0');
                if (n < 3 || v > 255 || !v) return 0;      // a NUL would end the name early, after any check of it
                s += 2;
                c = (char)v;
            }
        }
        k_append_n(t, &c, 1);
    }
    return s + 1;
}
