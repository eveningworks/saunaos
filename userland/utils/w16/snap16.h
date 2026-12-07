// snap16.h -- the byte stream a snapshot is written in and read back from
// (snap16.c): a buffer that grows, values in the host's order (a snapshot is
// read back only by the w16 that wrote it, struct sizes checked), and the
// first failure kept, so a section is checked once at its end.
//
// Depends on nothing of w16's, so the shared files that save their own state
// in a DOS snapshot (lin16.c, dosfs16.c) bring nothing else with them.
#ifndef W16_SNAP16_H
#define W16_SNAP16_H

#include <stddef.h>
#include <stdint.h>

// Written into a buffer that grows; the first failure is kept and every later write does nothing.
struct snap16_w {
    uint8_t *p;
    size_t n, cap;
    int err;
    char why[128];
};
void snap16_put(struct snap16_w *w, const void *v, size_t n);
void snap16_u32(struct snap16_w *w, uint32_t v);
void snap16_str(struct snap16_w *w, const char *s);          // NULL stays NULL
void snap16_tag(struct snap16_w *w, const char *tag);        // four characters: the section's name
void snap16_fail(struct snap16_w *w, const char *why);
// A pointer into the arena [lin, lin + size) as its offset plus one, 0 for NULL; anything else fails
// the save with `what` named.
uint32_t snap16_arena(struct snap16_w *w, const uint8_t *lin, uint32_t size, const void *p, const char *what);

// Read back from a buffer. A read past the end, a wrong tag or a bad size sets err (and zeros what it
// read); the caller checks err once, at the end of its section.
struct snap16_r {
    const uint8_t *p;
    size_t n, at;
    int err;
    char why[128];
};
void snap16_get(struct snap16_r *r, void *v, size_t n);
uint32_t snap16_ru32(struct snap16_r *r);
char *snap16_rstr(struct snap16_r *r);                       // allocated, or NULL (a NULL, or err set)
int snap16_rtag(struct snap16_r *r, const char *tag);        // 0, or -1 with err set
int snap16_rsize(struct snap16_r *r, size_t want, const char *what);   // a struct's size as written: 0 or -1
void snap16_bad(struct snap16_r *r, const char *why);
// An offset from snap16_arena() back to a pointer into the arena [lin, lin + size), `len` bytes of it;
// NULL for 0, and err for one past the arena.
uint8_t *snap16_rarena(struct snap16_r *r, uint8_t *lin, uint32_t size, uint32_t v, uint32_t len);

#endif
