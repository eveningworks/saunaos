#include "base/uecho.h"
#include <stdlib.h>
#include <string.h>

static int digit(char c, int base) {
    int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 99;
    return v < base ? v : -1;
}

int uecho_escape(const char *s, int octal3, char *out) {
    static const char FROM[] = "abefnrtv\\", TO[] = "\a\b\033\f\n\r\t\v\\";
    const char *at = *s ? strchr(FROM, *s) : 0;
    if (at) { *out = TO[at - FROM]; return 1; }
    if (*s == 'c' && !octal3) return -1;
    int base = 8, i = 0, max = 3, v = 0, n = 0;
    if (*s == 'x') { base = 16; i = 1; max = 2; }
    else if (*s == '0' && !octal3) i = 1;                 // the 0 is a mark, not a digit
    else if (digit(*s, 8) < 0 || !octal3) return 0;
    for (; n < max && digit(s[i], base) >= 0; n++) v = v * base + digit(s[i++], base);
    if (base == 16 && !n) return 0;
    *out = (char)v;
    return i;
}

// `-n`, `-e`, `-E` or any of them together; a word with another letter is text.
static int options(const char *a, int *newline, int *escapes) {
    if (a[0] != '-' || !a[1] || a[1 + strspn(a + 1, "neE")]) return 0;
    for (a++; *a; a++) {
        if (*a == 'n') *newline = 0;
        else *escapes = *a == 'e';
    }
    return 1;
}

char *uecho_text(char *const *argv, int argc, size_t *len) {
    int newline = 1, escapes = 0, i = 1;
    while (i < argc && options(argv[i], &newline, &escapes)) i++;
    size_t cap = 2, n = 0;
    for (int k = i; k < argc; k++) cap += strlen(argv[k]) + 1;
    char *b = malloc(cap);         // an escape is never longer than what it stands for
    if (!b) return 0;
    for (int first = i; i < argc; i++) {
        if (i > first) b[n++] = ' ';
        for (const char *s = argv[i]; *s;) {
            char c;
            int took = escapes && *s == '\\' ? uecho_escape(s + 1, 0, &c) : 0;
            if (took < 0) { *len = n; return b; }
            b[n++] = took ? c : *s;
            s += took + 1;
        }
    }
    if (newline) b[n++] = '\n';
    *len = n;
    return b;
}
