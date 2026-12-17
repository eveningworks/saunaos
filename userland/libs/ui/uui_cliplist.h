#ifndef UUI_CLIPLIST_H
#define UUI_CLIPLIST_H

// uui_cliplist -- a LIST OF CLIPBOARD ENTRIES: clipboard history's rows
// (Super+V, the emoji panel's Clipboard tab), one per copy, newest first.
// A row is the kind's icon, a picture's thumbnail when it is one, a line
// of what was copied and a dim line under it (where from, how long ago);
// a pinned row shows the pin. The HOVERED or focused row shows its two
// buttons, Pin and Remove, at its right -- Windows 11's history card.
//
// A one-column uui_grid (ui/uui_grid.h), so it has the grid's scrolling,
// overlay bar, hover, focus and keys; its selection is the accent ring.
// A click is the CALLER's to read (uui_cliplist_button_at(), then
// uui_cliplist_row_at()): a row's click pastes in the panel, which a
// list of its own cannot know.
//
// THE CALLER OWNS THE ROWS and their strings and thumbnails, kept alive
// while the list shows them; a thumbnail is already scaled to fit
// uui_cliplist_thumb_h().
#include "ui/uui_grid.h"

#ifdef __cplusplus
extern "C" {
#endif

struct uimg;

enum { UUI_CLIPLIST_TEXT = 1, UUI_CLIPLIST_FILES, UUI_CLIPLIST_IMAGE };
enum { UUI_CLIPLIST_BTN_NONE = 0, UUI_CLIPLIST_BTN_PIN, UUI_CLIPLIST_BTN_REMOVE };

struct uui_cliplist_row {
    int kind;                    // UUI_CLIPLIST_*
    const char *text;            // the line of what was copied
    const char *meta;            // the dim line: "Notepad · 2 min ago"
    const struct uimg *thumb;    // a picture's, or NULL
    int pinned;
};

struct uui_cliplist {
    struct uui_grid grid;        // FIRST: the grid's own ops take this pointer
    const struct uui_cliplist_row *rows;
    int count;
    // OWNED: the button the pointer is over, and on which row.
    int hot_btn, hot_row;
};

void uui_cliplist_init(struct uui_cliplist *l);
// Shows `rows` (`count`); the first is focused, the list at its top.
void uui_cliplist_set(struct uui_cliplist *l, const struct uui_cliplist_row *rows, int count);
// The same rows again after a change that keeps the list where it is (an
// entry pinned, one removed): the focus stays on `focus`, clamped.
void uui_cliplist_reset(struct uui_cliplist *l, const struct uui_cliplist_row *rows, int count,
                        int focus);
// One row's height, from the font: two lines and their padding.
int  uui_cliplist_row_h(void);
// The thumbnail's height a row has room for.
int  uui_cliplist_thumb_h(void);
// The focused row, or -1.
int  uui_cliplist_focused(const struct uui_cliplist *l);
// The row under (cx, cy), or -1.
int  uui_cliplist_row_at(const struct uui_cliplist *l, int cx, int cy);
// The button under (cx, cy) -- shown on the hovered or focused row only --
// and its row in `*row`; UUI_CLIPLIST_BTN_NONE elsewhere.
int  uui_cliplist_button_at(const struct uui_cliplist *l, int cx, int cy, int *row);
// Where row `row`'s button `btn` is on screen; 0 when not shown.
int  uui_cliplist_button_rect(const struct uui_cliplist *l, int row, int btn, int *x, int *y, int *w, int *h);

extern const struct uui_widget_ops uui_cliplist_ops;

#ifdef __cplusplus
}
#endif

#endif
