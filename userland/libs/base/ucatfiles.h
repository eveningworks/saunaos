#ifndef ULIB_UCATFILES_H
#define ULIB_UCATFILES_H

// The FILEs of a command line read as ONE stream, one after the other, "-"
// being standard input: what `hexdump a b` and `od a b` show. And the byte
// counts such a command takes.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif

struct ucatfiles {
    const char *tool;    // whose name starts a message
    char **names;
    int n, next;
    int exact;           // set by begin's `limited`: no byte is read that was not asked for
    int failed;          // a file could not be opened or read; said on stderr, and passed over
    FILE *in;            // NULL at the end
};

// No names at all is standard input. Returns 0 when nothing could be opened.
// `limited`: the caller stops after a count of bytes, and what follows them on
// standard input is the next program's, so nothing is read ahead.
int ucatfiles_begin(struct ucatfiles *c, const char *tool, char **names, int n, int limited);
// Up to `n` bytes, short only at the end of the last file.
size_t ucatfiles_read(struct ucatfiles *c, void *buf, size_t n);
// Past `n` bytes: how many there were. Seeks where it can.
uint64_t ucatfiles_skip(struct ucatfiles *c, uint64_t n);

// "512", "0x200", or a number and a unit: b (512), k or K, M, G (1024s).
// 0 when `s` is not one, or does not fit.
int ucatfiles_count(const char *s, uint64_t *out);

#ifdef __cplusplus
}
#endif
#endif
