#ifndef UUI_WORDVIEW_H
#define UUI_WORDVIEW_H

// uui_wordview -- A MACHINE WORD, READ EVERY WAY AT ONCE: a row each for hex,
// decimal and octal, one of them chosen, and under them the word's 64 bits,
// each a cell that a click turns over -- Windows' Calculator's Programmer
// rows over KCalc's bit field. For anything that shows a register, a mask or
// a page-table entry.
//
// THE CALLER OWNS THE VALUE: a click or Space only says what was asked for --
// uui_wordview_take() from on_widget -- and the caller, which knows what the
// word is of, sets `value` or `base` and draws again.
//
// Bits past the type's size are dim and take no click. A right-click on a row
// copies it. With the focus, the arrows move over rows and bits, and Space is
// a click there.
#include "base/uword.h"
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

struct uui_wordview {
    int x, y, w, h;
    uint64_t value;
    struct uword_type type;
    int base;                 // the chosen row: 16, 10 or 8
    int blank;                // no word to show: the rows empty, the bits dim
    int hovered, armed, taken, at;   // OWNED: cells (0-2 the rows, 3 + bit), or -1
    int focused;              // OWNED
    int menu_row;             // OWNED: what a right-click copies
};

void uui_wordview_init(struct uui_wordview *v);

// What a click or Space asked for since the last call.
enum { UUI_WORDVIEW_NONE = -1, UUI_WORDVIEW_HEX = 256, UUI_WORDVIEW_DEC, UUI_WORDVIEW_OCT };
// A bit, 0 to 63; UUI_WORDVIEW_HEX, _DEC or _OCT for a row; or NONE.
int uui_wordview_take(struct uui_wordview *v);

extern const struct uui_widget_ops uui_wordview_ops;

#ifdef __cplusplus
}
#endif

#endif
