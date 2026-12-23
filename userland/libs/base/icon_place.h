#ifndef ICON_PLACE_H
#define ICON_PLACE_H

#ifdef __cplusplus
extern "C" {
#endif

// WHERE EACH ICON OF A HAND-ARRANGED VIEW IS: a cell for every item, which
// the person chose by dragging or which it took because it was free -- the
// desktop's rules, with no drawing, no pixels and no file in them.
// icon_grid.h is the other half, cells to pixels.
//
// AN ITEM IS AN INDEX of the caller's list, and a cell is (col, row). The
// caller keeps the cells by NAME and gives them back after its list changed:
//
//     icon_place_begin(&p, n, cols, rows)     every item off the grid
//     icon_place_put(&p, i, col, row)         one with a saved cell
//     icon_place_rest(&p, order, count)       the others, into free cells
//
// The screen is `cols` x `rows` cells: what fits, and so what a drop is kept
// inside. A list longer than that runs on to the right of it.
struct icon_cell { int col, row; };   // -1,-1: not on the grid

struct icon_place {
    int n, cols, rows;
    struct icon_cell *at;     // where item i is shown
    // THE SAVED CELL OF AN ITEM SHOWN ELSEWHERE, because this screen does not
    // have it (icon_place_rest()); -1,-1 for one shown where it was saved.
    // Always off this screen, so never in a drop's way.
    struct icon_cell *home;
    int cap;
};

// Room for `n` items and all of them off the grid; 0 with no memory, the
// placing then empty (n 0).
int  icon_place_begin(struct icon_place *p, int n, int cols, int rows);
void icon_place_free(struct icon_place *p);

// Item i was saved at (col, row), on this screen or not.
void icon_place_put(struct icon_place *p, int i, int col, int row);

// The items of `order` with no cell yet take the first free ones, down each
// column and then the next (Windows' rule for a new shortcut); an item in
// nobody's order stays off the grid. Then a cell off the screen -- a smaller
// resolution, bigger icons -- is SHOWN in the nearest free one on it, with
// its saved cell kept as `home`, so that a bigger screen puts it back (KDE
// keeps positions per screen; Windows moves them for good).
void icon_place_rest(struct icon_place *p, const int *order, int count);

// The cell nearest (col, row) that no other item than `except` has, ring by
// ring; (col, row) itself when the whole screen is taken.
struct icon_cell icon_place_nearest(const struct icon_place *p, int col, int row, int except);

// Item i DRAGGED (`moved`) or only pressed, and let go over (col, row): it
// goes to the nearest free cell on the screen. 1 when the caller has a cell
// to save -- also for one dragged back onto the cell it is shown in while its
// home is elsewhere: it was put there on purpose.
int  icon_place_drop(struct icon_place *p, int i, int col, int row, int moved);

// SEVERAL dragged as one, by (dcol, drow): `item` lists them. Each keeps its
// place in the formation where it can, and none is in another's way. Every one
// is the caller's to save.
void icon_place_drop_set(struct icon_place *p, const int *item, int count, int dcol, int drow);

// "col,row", as it is saved: into `out`, and back. A value that is not one, or
// past any screen, is refused with 0.
void icon_cell_format(char *out, int cap, struct icon_cell c);
int  icon_cell_parse(const char *s, struct icon_cell *out);

#ifdef __cplusplus
}
#endif

#endif
