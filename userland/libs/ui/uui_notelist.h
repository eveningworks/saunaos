#ifndef UUI_NOTELIST_H
#define UUI_NOTELIST_H

#include "ui/uui_para.h"
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

// uui_notelist -- RELEASE NOTES AS ROWS: each a chip naming its kind (NEW,
// IMPROVED, FIXED) beside the note, wrapped and selectable; then ONE
// folded row for the changes nobody sees ("Under the hood -- 14 changes
// you won't see: Kernel 6, Toolkit 5") that a click opens, each of those
// under its area's name -- the update details of KDE Discover and GNOME
// Software. Software's Updates page.
//
// THE TEXT IS COPIED (uui_notelist_set()). Each note is a uui_para, so
// drag, double click, Ctrl+C and the right-click menu work on it; the
// list is a CONTAINER of them, and the router reaches them itself.
//
// HOW TALL IT IS DEPENDS ON HOW WIDE: a layout has no height-for-width,
// so the owner says the width it will be laid out at with
// uui_notelist_set_width() before the layout runs (natural_size answers
// for that width, and 60 average characters until it is told).

enum uui_note_kind { UUI_NOTE_NEW, UUI_NOTE_IMPROVED, UUI_NOTE_FIXED, UUI_NOTE_HIDDEN };

struct uui_note {
    int kind;               // enum uui_note_kind
    const char *area;       // UUI_NOTE_HIDDEN: its area ("Kernel"), the chip's word
    const char *text;
};

struct uui_notelist {
    int x, y, w, h;
    int wrap_w;             // uui_notelist_set_width(); 0 = 60 average characters
    uint32_t bg;            // what it is drawn on: a colour or UUI_ROLE(); UNSET = field_bg
    int open;               // the folded row is open
    int toggled;            // set when a click opened or shut the fold: the app reads and clears it
    // --- OWNED ----------------------------------------------------------
    struct uui_para *para;  // the notes, visible kinds first, then the hidden ones
    struct uui_item *items;
    int *kind;
    char (*chip)[24];       // the word on each note's chip
    int count, nvis, cap;
    char fold_text[160];
    int fold_y, fold_h;     // the folded row's rect, from set_geometry
    int hover_fold, press_fold;
};

void uui_notelist_init(struct uui_notelist *l);
// The notes, in order: the hidden ones are those of kind UUI_NOTE_HIDDEN,
// wherever they fall. 1, or 0 when memory ran out (the list then shows
// what fitted).
int  uui_notelist_set(struct uui_notelist *l, const struct uui_note *notes, int n);
void uui_notelist_set_width(struct uui_notelist *l, int w);
void uui_notelist_free(struct uui_notelist *l);
// Ctrl+C and Ctrl+Insert copy a note's selection. 1 when it took the key.
int  uui_notelist_key(struct uui_notelist *l, int key, unsigned mods);
// The number of notes shown: the visible kinds, and the hidden ones while open.
int  uui_notelist_shown(const struct uui_notelist *l);

extern const struct uui_widget_ops uui_notelist_ops;

#ifdef __cplusplus
}
#endif

#endif
