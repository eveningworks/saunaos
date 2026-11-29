// fnmatch() -- see include/fnmatch.h for what it matches.
//
// ONE BACKTRACK POINT, NOT RECURSION: a mismatch after a `*` retries
// from that star with one more character eaten, and a later `*`
// replaces the point. That is linear in the string for each star, so
// `*a*a*a*b` against a long run of `a` cannot explode the way a
// recursive matcher does. It stays correct under FNM_PATHNAME because a
// star there never eats a `/`, so an earlier star can never be the one
// that should have taken more.
#include <fnmatch.h>
#include <ctype.h>
#include <string.h>

// The code point at `s` and its length. A byte that does not start a
// valid sequence is one character on its own.
static int utf8_next(const unsigned char *s, unsigned *cp) {
    unsigned c = s[0];
    int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (n <= 1) { *cp = c; return 1; }
    unsigned v = c & (0x7f >> n);
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xc0) != 0x80) { *cp = c; return 1; }
        v = (v << 6) | (s[i] & 0x3f);
    }
    *cp = v;
    return n;
}

static unsigned fold(unsigned c, int flags) {
    return (flags & FNM_CASEFOLD) && c < 0x80 ? (unsigned)tolower((int)c) : c;
}

static int in_class(const char *name, int len, unsigned c) {
    if (c >= 0x80) return 0;   // the classes are the C locale's
    int ch = (int)c;
    static const struct { const char *n; int (*f)(int); } CL[] = {
        { "alnum", isalnum }, { "alpha", isalpha }, { "blank", isblank },
        { "cntrl", iscntrl }, { "digit", isdigit }, { "graph", isgraph },
        { "lower", islower }, { "print", isprint }, { "punct", ispunct },
        { "space", isspace }, { "upper", isupper }, { "xdigit", isxdigit },
    };
    for (unsigned i = 0; i < sizeof CL / sizeof CL[0]; i++)
        if ((int)strlen(CL[i].n) == len && memcmp(CL[i].n, name, (size_t)len) == 0)
            return CL[i].f(ch) != 0;
    return 0;
}

// A bracket expression at `p` (just past the `[`) against `c`. Returns
// the length of the expression after the `[` with *hit set, or 0 when
// it is not closed -- the caller then matches the `[` literally.
static int bracket(const char *p, unsigned c, int flags, int *hit) {
    const char *start = p;
    int neg = 0, any = 0;
    if (*p == '!' || *p == '^') { neg = 1; p++; }
    unsigned fc = fold(c, flags);
    int first = 1;
    while (*p && (*p != ']' || first)) {
        first = 0;
        if (p[0] == '[' && p[1] == ':') {
            const char *e = strstr(p + 2, ":]");
            if (e) {
                if (in_class(p + 2, (int)(e - (p + 2)), c)) any = 1;
                p = e + 2;
                continue;
            }
        }
        unsigned lo;
        if (*p == '\\' && !(flags & FNM_NOESCAPE) && p[1]) p++;
        p += utf8_next((const unsigned char *)p, &lo);
        unsigned hi = lo;
        if (p[0] == '-' && p[1] && p[1] != ']') {
            p++;
            if (*p == '\\' && !(flags & FNM_NOESCAPE) && p[1]) p++;
            p += utf8_next((const unsigned char *)p, &hi);
        }
        if (lo <= c && c <= hi) any = 1;
        else if (fold(lo, flags) <= fc && fc <= fold(hi, flags)) any = 1;
    }
    if (*p != ']') return 0;
    *hit = neg ? !any : any;
    return (int)(p + 1 - start);
}

int fnmatch(const char *pattern, const char *string, int flags) {
    const char *p = pattern, *s = string;
    const char *star_p = 0, *star_s = 0;   // the backtrack point
    int pathname = (flags & FNM_PATHNAME) != 0;

    for (;;) {
        // A LEADING PERIOD: the string's first character, or one after a
        // `/` under FNM_PATHNAME. Only a literal `.` takes it.
        int leading = (flags & FNM_PERIOD) && *s == '.' &&
                      (s == string || (pathname && s[-1] == '/'));
        if (*p == '*') {
            while (*p == '*') p++;
            if (leading) return FNM_NOMATCH;
            star_p = p;
            star_s = s;
            continue;
        }
        if (!*s) {
            if (!*p) return 0;
            goto retry;
        }
        unsigned c;
        int clen = utf8_next((const unsigned char *)s, &c);
        if (*p == '?') {
            if (leading || (pathname && c == '/')) goto retry;
            p++;
            s += clen;
            continue;
        }
        if (*p == '[') {
            int hit = 0;
            int n = (pathname && c == '/') ? 0 : bracket(p + 1, c, flags, &hit);
            if (n) {
                if (!hit || leading) goto retry;
                p += 1 + n;
                s += clen;
                continue;
            }
            if (pathname && c == '/') goto retry;
            // Not a bracket after all: `[` stands for itself, below.
        }
        {
            const char *q = p;
            if (*q == '\\' && !(flags & FNM_NOESCAPE) && q[1]) q++;
            if (!*q) goto retry;
            unsigned pc;
            int plen = utf8_next((const unsigned char *)q, &pc);
            if (fold(pc, flags) != fold(c, flags)) goto retry;
            p = q + plen;
            s += clen;
            continue;
        }
    retry:
        // Give the last star one more character, if it may have it.
        if (!star_p || !*star_s) return FNM_NOMATCH;
        {
            unsigned sc;
            int n = utf8_next((const unsigned char *)star_s, &sc);
            if (pathname && sc == '/') return FNM_NOMATCH;
            star_s += n;
        }
        p = star_p;
        s = star_s;
    }
}
