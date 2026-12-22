#ifndef CALC_HISTORY_H
#define CALC_HISTORY_H

// THE SUMS WORKED OUT, newest first, kept in the person's state folder
// (~/.local/state/calculator/history, theirs alone) so they survive the
// window. ONE LIST FOR EVERY CALCULATOR: each change reads the file first,
// changes that and writes it whole, and a window reads it again when it
// comes to the front.
#include "apps/apps/calculator/calc_prog.h"

#define CALC_HISTORY_MAX 100

struct calc_hist_item {
    char *expr;      // base/uexpr.h's language, the previous answer written out
    double value;
    int radians;     // what its angles were in; 0 for a sum that has none
    // A Programmer sum instead: `expr` is calc_prog_plain()'s, `word` its answer.
    int is_prog;
    struct prog_mode mode;
    uint64_t word;
};

struct calc_history {
    struct calc_hist_item item[CALC_HISTORY_MAX];
    int count;
};

// Zeroed before the first load. 1 when the list is not what it was; a file
// that is there and cannot be read leaves it alone.
int  calc_history_load(struct calc_history *h);
// Adds a copy of `it` at the front -- not one the same as the newest -- and saves. 0,
// or a negative errno when it is not saved: the list has it either way, and
// keeps it until a save succeeds.
int  calc_history_add(struct calc_history *h, const struct calc_hist_item *it);
int  calc_history_clear(struct calc_history *h);

#endif
