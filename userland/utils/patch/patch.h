#ifndef PATCH_H
#define PATCH_H

// /bin/patch in three parts: read.c takes the patch apart, apply.c fits its
// hunks to a file's lines, patch.c finds the files and puts the results there.
#include <stddef.h>
#include "base/uappend.h"
#include "base/udiff.h"

// The exit status: some of it did not fit; the patch or a file is no good.
enum { REJECTED = 1, TROUBLE = 2 };

struct pline {
    char op;              // ' ', '-' or '+'
    int open;             // the file ends here, with no newline
    const char *s;
    size_t len;
};

struct hunk {
    int a, an, b, bn;     // lines from 0; an and bn as the lines below count them
    struct pline *line;
    int n;
    int above, below;     // unchanged lines it starts and ends with
    const char *where;    // the rest of its @@ line
    size_t where_len;
};

enum { OLD, NEW, INDEX, NAMES };

struct section {          // what the patch does to one file
    char *name[NAMES];    // as written; NULL for one it does not have, and for /dev/null
    int absent[2];        // there is no file before it, or after it
    char *from, *to;      // a rename or a copy, git's; without its a/ and b/
    int copy;
    int uncopy;           // a copy taken back: `from` is to go, once its hunks are out
    int mode[2];          // git's, for the file before and after; 0 when not said
    int link;             // a symbolic link or a submodule, git's: SaunaOS has neither
    int follows;          // right after the one before: the same diff, so its copies are
                          // of files as they were before any of it
    int binary;           // git said the file differs, and not how
    struct hunk *hunk;
    int nhunks;
    int first, last;      // the lines of the patch that lead up to it, for a message
};

struct patch {
    struct udiff_text text;
    struct section *section;
    int n;
};

void die(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
void no_memory(void) __attribute__((noreturn));

// Takes `data` apart; ends the program when it is no patch, or a broken one.
// `reverse`: as if it had been made the other way round.
void patch_read(struct patch *p, const char *data, size_t n, int reverse);

struct result {
    int fuzz, offset;     // of a hunk that fitted
    int at;               // the line it went to in the new file, from 1; or was to go to
    int failed;
    int grown;            // lines the hunks before it added: the new file's numbering
};

// The lines of `in` with the hunks that fit, added to `out`; one result for
// each hunk. Returns how many did not fit, or -1 when the first one shows that
// the whole patch is there already (never with `force`).
int patch_apply(const struct section *s, const struct udiff_text *in, int max_fuzz, int force,
                struct k_text *out, struct result *result);

#endif
