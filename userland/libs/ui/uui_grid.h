#ifndef UUI_GRID_H
#define UUI_GRID_H

// uui_grid -- a GRID OF EQUAL CELLS the caller paints, one selected: a
// character map's glyphs (the Character Map), an icon picker, a board.
// GtkFlowBox and WinUI's GridView in shape: the widget owns the layout,
// the scrolling, the selection and the keys; the caller owns the cell.
//
// THE CELLS FILL THE WIDTH: as many columns as `cell_w` fits, each then
// widened to share the leftover, so a resize reflows rather than leaving
// a ragged right edge. Rows scroll, with the overlay scrollbar.
//
// THE SELECTION IS DRAWN BY THE WIDGET (uui_select_fill(), the design
// language's soft fill) and the caller is told it is painting a selected
// cell: its ink is the ordinary one, its ground UTHEME_SELECTION.
// A click selects; a DOUBLE click or Enter ACTIVATES, parked for
// uui_grid_take(). Arrows move by one cell and one row, Page Up/Down by
// a screenful, Home/End to the ends.
//
// SECTIONS (uui_grid_set_sections()) part the cells under headings that scroll
// with them, each section starting a row of its own: GtkListView's section
// headers, WinUI's grouped GridView. The cells stay ONE list, 0..count-1, so
// the selection, the keys and uui_grid_take() know nothing of headings.
#include <stdint.h>
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { UUI_GRID_SELECTED = 1, UUI_GRID_HOT = 2, UUI_GRID_FOCUSED = 4 };

// Paint cell `index` in the rect given; `state` is UUI_GRID_* bits. The
// ground is already painted (and the selection's fill). A LOOKUP, like
// every draw callback: no file read, no decode.
typedef void (*uui_grid_cell_fn)(struct ugfx_surface *s, void *ctx, int index,
                                 int x, int y, int w, int h, int state);

// `count` cells under one heading. The strings are the caller's and outlive the grid's use of them.
struct uui_grid_section {
    const char *title;          // NULL: no heading, only a new row
    const char *note;           // quiet, after the title: "54 programs"
    const char *action;         // at the right edge with a down arrow, for a menu: "Sort: Name". NULL: none
    int count;                  // the last section takes whatever is left, too
    int big;                    // a page's title, not a group's: the title font, no line under it
    int opens;                  // the title is a link (uui_grid_take_heading())
};

struct uui_grid {
    int x, y, w, h;
    int count;
    int cell_w, cell_h;         // the smallest cell; columns are widened from it
    int selected;               // -1 for none
    int scroll;                 // pixels
    uui_grid_cell_fn cell;
    void *ctx;
    uint32_t bg;   // UUI_COLOR_UNSET = field_bg; a cell callback reads uui_grid_c_bg()
    // 1: a 2px accent ring round the selected cell whether or not the grid
    // has focus -- the emoji picker, where focus stays in the search field.
    int ring;
    // 1: ONE click opens a cell (uui_grid_take()), as a page of pictures does;
    // 0, as init leaves it: a double click. Set after init.
    int click_opens;
    int head_in;                // headings start and end this far inside the cells: where a cell's picture does
    // OWNED
    int hot, armed, activated, focused;
    int bar_hot, bar_drag, bar_grab;
    int last_click;
    uint64_t last_click_ns;
    const struct uui_grid_section *sec;
    int nsec;
    int head_hot, head_armed, head_taken;   // a heading's title or action: head_part(), 0 none
};

void uui_grid_init(struct uui_grid *g, int cell_w, int cell_h);
// The ground the grid draws on, resolved against the live theme.
uint32_t uui_grid_c_bg(const struct uui_grid *g);
void uui_grid_set(struct uui_grid *g, int count, uui_grid_cell_fn cell, void *ctx);
// The cells' sections, borrowed; n 0: none. BEFORE uui_grid_set(), whose count they are of: it is what
// brings the scroll back in range.
void uui_grid_set_sections(struct uui_grid *g, const struct uui_grid_section *sec, int n);
// The section whose title (one that `opens`) or action was clicked since the last call, or -1; *action says which.
int  uui_grid_take_heading(struct uui_grid *g, int *action);
// Where section `sec`'s title or action is; 0 when it has none or it is scrolled out of view.
int  uui_grid_heading_rect(const struct uui_grid *g, int sec, int action, int *x, int *y, int *w, int *h);
// Selects `index` (or -1) and scrolls it into view.
void uui_grid_select(struct uui_grid *g, int index);
// The cell a double-click (one click with `click_opens`) or Enter activated since the last call, or -1.
int  uui_grid_take(struct uui_grid *g);
int  uui_grid_columns(const struct uui_grid *g);
// A cell's width as the grid is laid out (its `w` set): for a `cell_h` that follows the width, as a picture's does.
int  uui_grid_cell_width(const struct uui_grid *g);
// Where cell `index` is on screen; 0 when it is scrolled out of view.
int  uui_grid_cell_rect(const struct uui_grid *g, int index, int *x, int *y, int *w, int *h);

// All its rows and headings, as wide as it is: the height at which it does not scroll.
int  uui_grid_content_h(const struct uui_grid *g);
// The cell at a point of the window, or -1. `hot` is only where the pointer last MOVED: uui_grid_set() forgets it.
int  uui_grid_cell_at(const struct uui_grid *g, int cx, int cy);

extern const struct uui_widget_ops uui_grid_ops;

#ifdef __cplusplus
}
#endif

#endif
