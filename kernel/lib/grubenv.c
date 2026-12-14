// See grubenv.h. Compiled into the kernel and, as a shared source, into
// libbase -- so it names nothing but string.h.
#include "grubenv.h"
#include "string.h"

int grubenv_set(char *out, const char *old, const char *name, const char *value) {
    int n = (int)sizeof GRUBENV_HEAD - 1;
    int nl = (int)k_strlen(name);
    k_memcpy(out, GRUBENV_HEAD, (size_t)n);
    if (old && !k_strncmp(old, GRUBENV_HEAD, (size_t)n)) {
        for (const char *l = old + n; *l && *l != '#'; ) {
            const char *e = k_strchr(l, '\n');
            if (!e) break;
            int len = (int)(e - l) + 1;
            if (k_strncmp(l, name, (size_t)nl) || l[nl] != '=') {
                if (n + len > GRUBENV_SIZE) return -1;
                k_memcpy(out + n, l, (size_t)len);
                n += len;
            }
            l = e + 1;
        }
    }
    if (value) {
        // GRUB escapes these two inside a value; one needing them is
        // refused rather than stored in a form GRUB reads back otherwise.
        if (k_strchr(value, '\n') || k_strchr(value, '\\')) return -1;
        int len = (int)k_strlen(value);
        if (n + nl + 1 + len + 1 > GRUBENV_SIZE) return -1;
        k_memcpy(out + n, name, (size_t)nl);
        out[n + nl] = '=';
        k_memcpy(out + n + nl + 1, value, (size_t)len);
        out[n + nl + 1 + len] = '\n';
        n += nl + 1 + len + 1;
    }
    k_memset(out + n, '#', (size_t)(GRUBENV_SIZE - n));
    return 0;
}

// Line by line, so a COMMENT naming the word (grub.cfg explains
// `kernel=previous` above its entry) is never the hit: the title of the
// `menuentry` line most recently opened, when a non-comment line inside
// it holds the word.
static int entry_title(const char *p, char *title, int cap) {
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"' && *p != '\'') return 0;
    char quote = *p++;
    int n = 0;
    for (; *p && *p != quote && *p != '\n'; p++) {
        if (n + 1 >= cap) return 0;
        title[n++] = *p;
    }
    if (*p != quote) return 0;
    title[n] = 0;
    return 1;
}

int grubenv_entry_with(const char *cfg, const char *word, char *title, int cap) {
    int in_entry = 0;
    size_t wl = k_strlen(word);
    for (const char *l = cfg; l && *l; ) {
        const char *e = k_strchr(l, '\n');
        const char *end = e ? e : l + k_strlen(l);
        const char *p = l;
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        if (p < end && *p != '#') {
            if (!k_strncmp(p, "menuentry", 9) && (p[9] == ' ' || p[9] == '\t'))
                in_entry = entry_title(p + 9, title, cap);
            else if (*p == '}')
                in_entry = 0;
            else if (in_entry)
                for (const char *q = p; q + wl <= end; q++)
                    if (!k_strncmp(q, word, wl)) return 1;
        }
        l = e ? e + 1 : 0;
    }
    return 0;
}
