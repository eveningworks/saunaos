// base/umode.h: chmod's MODE grammar.
//
//   mode   := octal | clause (',' clause)*
//   clause := [ugoa]* action+
//   action := op ( [rwxXst]* | [ugo] )      op := '+' | '-' | '='
//
// Each clause applies to the mode as the clauses before it left it, so
// `u=rw,+X` sees the x that `u=rw` just cleared, as GNU's does.
#include "base/umode.h"

#define WHO_U (04000 | 0700)
#define WHO_G (02000 | 0070)
#define WHO_O (01000 | 0007)
#define ALL   07777

static int octal(const char *s, mode_t old, int is_dir, mode_t *out) {
    mode_t v = 0;
    int n = 0;
    for (; *s; s++, n++) {
        if (*s < '0' || *s > '7') return -1;
        v = v * 8 + (mode_t)(*s - '0');
        if (v > ALL) return -1;
    }
    if (is_dir && n < 5) v |= old & 06000;
    *out = v;
    return 0;
}

static int is_op(char c) { return c == '+' || c == '-' || c == '='; }

int umode_apply(const char *spec, mode_t old, int is_dir, mode_t umask, mode_t *out) {
    if (!spec || !*spec) return -1;
    if (*spec >= '0' && *spec <= '7') return octal(spec, old, is_dir, out);
    const char *p = spec;
    mode_t cur = old & ALL;
    for (;;) {
        mode_t who = 0;
        for (;; p++) {
            if (*p == 'u') who |= WHO_U;
            else if (*p == 'g') who |= WHO_G;
            else if (*p == 'o') who |= WHO_O;
            else if (*p == 'a') who |= ALL;
            else break;
        }
        if (!is_op(*p)) return -1;
        mode_t aff = who ? who : ALL;
        while (is_op(*p)) {
            char op = *p++;
            mode_t val = 0;
            if (*p == 'u' || *p == 'g' || *p == 'o') {
                // A copy: that class's rwx, as all three classes' (`g=u`).
                int shift = *p == 'u' ? 6 : *p == 'g' ? 3 : 0;
                val = ((cur >> shift) & 7) * 0111;
                p++;
            } else {
                for (;; p++) {
                    if (*p == 'r') val |= 0444;
                    else if (*p == 'w') val |= 0222;
                    else if (*p == 'x') val |= 0111;
                    else if (*p == 'X') { if (is_dir || (cur & 0111)) val |= 0111; }
                    else if (*p == 's') val |= 06000;
                    else if (*p == 't') val |= 01000;
                    else break;
                }
            }
            val &= aff;
            if (!who) val &= ~umask;
            if (op == '+') cur |= val;
            else if (op == '-') cur &= ~val;
            else {
                mode_t keep = is_dir ? (mode_t)(06000 & ~val) : 0;
                cur = (cur & ~(aff & ~keep)) | val;
            }
        }
        if (*p == '\0') break;
        if (*p != ',' || p[1] == '\0') return -1;
        p++;
    }
    *out = cur;
    return 0;
}

void umode_string(mode_t m, char out[10]) {
    static const char rwx[] = "rwxrwxrwx";
    for (int i = 0; i < 9; i++) out[i] = (m & (0400u >> i)) ? rwx[i] : '-';
    if (m & 04000) out[2] = (m & 0100) ? 's' : 'S';
    if (m & 02000) out[5] = (m & 0010) ? 's' : 'S';
    if (m & 01000) out[8] = (m & 0001) ? 't' : 'T';
    out[9] = '\0';
}
