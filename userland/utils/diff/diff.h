#ifndef DIFF_H
#define DIFF_H

// /bin/diff in two parts: diff.c finds the files and compares them, show.c
// writes what changed.
#include <time.h>
#include "base/udiff.h"

struct settings {
    int unified;             // lines of context, or -1 for the plain form
    int blank_lines;         // -B: a change of nothing but blank lines is none
    int blanks;              // ...and a line of blanks is a blank one (-b, -w)
    int functions;           // -p
    int color;
    const char *label[2];    // instead of the names and times
};
extern struct settings g_set;

struct shown {
    const char *name;
    struct timespec time;    // {0, 0}: there is no such file
    struct udiff_text text;
};

// Is any of the `n` changes one to report?
int show_any(const struct shown f[2], const struct udiff_change *c, int n);
// Writes them; `heading` first (NULL for none), the line that names two files in folders.
void show(const struct shown f[2], const struct udiff_change *c, int n, const char *heading);

#endif
