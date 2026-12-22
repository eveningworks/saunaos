#ifndef CALC_HISTORY_H
#define CALC_HISTORY_H

// THE SUMS WORKED OUT, newest first, kept in the person's state folder
// (~/.local/state/calculator/history, theirs alone) so they survive the
// window. ONE LIST FOR EVERY CALCULATOR: each change reads the file first,
// changes that and writes it whole, and a window reads it again when it
// comes to the front.
#define CALC_HISTORY_MAX 100

struct calc_hist_item {
    char *expr;      // base/uexpr.h's language, the previous answer written out
    double value;
    int radians;     // what its angles were in; 0 for a sum that has none
};

struct calc_history {
    struct calc_hist_item item[CALC_HISTORY_MAX];
    int count;
};

// Zeroed before the first load. 1 when the list is not what it was; a file
// that is there and cannot be read leaves it alone.
int  calc_history_load(struct calc_history *h);
// Adds one at the front -- not one the same as the newest -- and saves. 0,
// or a negative errno when it is not saved: the list has it either way, and
// keeps it until a save succeeds.
int  calc_history_add(struct calc_history *h, const char *expr, double value, int radians);
int  calc_history_clear(struct calc_history *h);

#endif
