#ifndef ULIB_UDIFF_H
#define ULIB_UDIFF_H

// What changed between two texts, line by line: the shortest list of lines
// taken out and put in that turns one into the other (Myers' O(ND), as git's
// and GNU diff's). For /bin/diff, and for anything that shows two versions.
//
//     struct udiff_text a, b;
//     struct udiff_change *c;
//     udiff_split(&a, old, old_len);
//     udiff_split(&b, new, new_len);
//     int n = udiff(&a, &b, 0, &c);     // -1: out of memory
//     for (int i = 0; i < n; i++) ... a.line[c[i].a] and c[i].an of them became c[i].bn from b.line[c[i].b]
//
// The lines point into the caller's text, which must outlive them.
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

struct udiff_line {
    const char *s;      // not terminated
    size_t len;         // without the newline
    int same;           // udiff()'s: lines that count as equal have the same number, in both texts
};

struct udiff_text {
    struct udiff_line *line;
    int n;
    int open_end;       // the last line has no newline
};

// `an` lines from `a` on were replaced by the `bn` from `b` on; either count
// may be 0, never both. In order, with an unchanged line between any two.
struct udiff_change { int a, an, b, bn; };

enum {
    UDIFF_CASE = 1,      // a letter equals its capital
    UDIFF_BLANKS = 2,    // any run of blanks equals any other, and none at a line's end
    UDIFF_NO_BLANKS = 4, // blanks are not looked at
};

int udiff_split(struct udiff_text *t, const char *s, size_t n);   // 0: out of memory, or too many lines
void udiff_free(struct udiff_text *t);

// How many changes, in `*out` (free() it); -1 when memory is out. A last line
// with no newline differs from the same line with one, unless blanks are
// ignored. Two very large texts with little in common get a list that is
// right but may be longer than the shortest: that one would take hours.
int udiff(struct udiff_text *a, struct udiff_text *b, int flags, struct udiff_change **out);

#ifdef __cplusplus
}
#endif
#endif
