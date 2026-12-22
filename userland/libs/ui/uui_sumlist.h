#ifndef UUI_SUMLIST_H
#define UUI_SUMLIST_H

// uui_sumlist -- a LIST OF SUMS AND THEIR ANSWERS: the Calculator's
// History panel, one row per sum, newest first, the sum dim above its
// answer and both at the right edge, where digits line up. Windows'
// Calculator's history list.
//
// ONE CLICK TAKES A ROW (committed on the release, so a press dragged off
// takes nothing), as Enter does on the focused one: ask with
// uui_sumlist_take() from on_widget.
//
// A one-column uui_grid (ui/uui_grid.h), so scrolling, the overlay bar,
// hover, focus and the arrow keys are the grid's. A ROW IS SELECTED ONLY
// WHILE THE LIST HAS THE FOCUS, which starts at the first in view: so an app
// that takes the focus away on the next key unmarks the sum it reused.
//
// THE CALLER OWNS THE ROWS and their strings, kept alive while shown.
#include "ui/uui_grid.h"

#ifdef __cplusplus
extern "C" {
#endif

struct uui_sumlist_row {
    const char *sum;       // "1920 × 1,25", UTF-8, as a person reads it
    const char *answer;    // "2 400"
};

struct uui_sumlist {
    struct uui_grid grid;        // FIRST: the grid's own ops take this pointer
    const struct uui_sumlist_row *rows;
    int count;
    const char *empty;           // said in the middle of an empty list, or NULL
    int taken;                   // OWNED: parked for uui_sumlist_take()
};

void uui_sumlist_init(struct uui_sumlist *l);
// Shows `rows` (`count`) from the top, none selected.
void uui_sumlist_set(struct uui_sumlist *l, const struct uui_sumlist_row *rows, int count);
// The row a click or Enter took since the last call, or -1.
int  uui_sumlist_take(struct uui_sumlist *l);
// The row under (cx, cy), or -1.
int  uui_sumlist_row_at(const struct uui_sumlist *l, int cx, int cy);
// One row's height, from the font.
int  uui_sumlist_row_h(void);

extern const struct uui_widget_ops uui_sumlist_ops;

#ifdef __cplusplus
}
#endif

#endif
