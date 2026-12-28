// See ucatfiles.h.
#include "base/ucatfiles.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static int next_file(struct ucatfiles *c) {
    for (;;) {
        if (c->in && c->in != stdin) fclose(c->in);
        c->in = 0;
        if (c->next >= c->n) return 0;
        const char *p = c->names[c->next++];
        c->in = strcmp(p, "-") ? fopen(p, "r") : stdin;
        if (c->in) {
            if (c->exact) setvbuf(c->in, 0, _IONBF, 0);
            return 1;
        }
        fprintf(stderr, "%s: %s: %s\n", c->tool, p, strerror(errno));
        c->failed = 1;
    }
}

int ucatfiles_begin(struct ucatfiles *c, const char *tool, char **names, int n, int limited) {
    static char *standard_input[] = { "-" };
    *c = (struct ucatfiles){ tool, n ? names : standard_input, n ? n : 1, 0, limited, 0, 0 };
    return next_file(c);
}

size_t ucatfiles_read(struct ucatfiles *c, void *buf, size_t n) {
    size_t got = 0;
    while (got < n && c->in) {
        size_t r = fread((char *)buf + got, 1, n - got, c->in);
        got += r;
        if (r) continue;
        if (ferror(c->in)) {
            fprintf(stderr, "%s: %s: %s\n", c->tool, c->names[c->next - 1], strerror(errno));
            c->failed = 1;
        }
        next_file(c);
    }
    return got;
}

uint64_t ucatfiles_skip(struct ucatfiles *c, uint64_t n) {
    uint64_t at = 0;
    // A seek where the only file has one; a pipe is read past.
    if (n && c->n == 1 && c->in && fseek(c->in, 0, SEEK_END) == 0) {
        long end = ftell(c->in);
        at = end > 0 && n > (uint64_t)end ? (uint64_t)end : n;
        if (end <= 0) at = 0;             // a device says 0, and has bytes all the same
        fseek(c->in, (long)at, SEEK_SET);
    }
    char b[512];
    while (at < n) {
        size_t r = ucatfiles_read(c, b, n - at < sizeof b ? (size_t)(n - at) : sizeof b);
        if (!r) break;
        at += r;
    }
    return at;
}

int ucatfiles_count(const char *s, uint64_t *out) {
    char *e;
    if (*s < '0' || *s > '9') return 0;
    errno = 0;
    uint64_t v = strtoull(s, &e, s[0] == '0' && (s[1] == 'x' || s[1] == 'X') ? 16 : 10);
    unsigned shift = *e == 'b' ? 9 : *e == 'k' || *e == 'K' ? 10 : *e == 'M' ? 20 : *e == 'G' ? 30 : 0;
    if (shift) e++;
    if (errno || *e || (shift && v >> (64 - shift))) return 0;
    *out = v << shift;
    return 1;
}
