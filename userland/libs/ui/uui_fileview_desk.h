#ifndef UUI_FILEVIEW_DESK_H
#define UUI_FILEVIEW_DESK_H

#include "base/icon_place.h"
#include "ui/uui_fileview.h"

#ifdef __cplusplus
extern "C" {
#endif

// A DESKTOP OVER A FOLDER: uui_fileview's fourth mode (UUI_FILEVIEW_DESK),
// its icons standing where the person put them, over whatever picture is
// already on the surface. Explorer's desktop is its folder windows' view in
// the same way. The listing, the selection and the marks, the double click,
// rename and the drag are the view's own; what is here is the cells
// (base/icon_place.h's rules), the look, and a drag that moves the icons.
//
// The caller sets `fv->desk` to one of these, the view not navigable, and
// then the mode. It does not scroll, has no "..", and takes no head.
//
// **NOTHING IS PAINTED UNDER THE ICONS**: the caller has drawn the ground, in
// the same pass and clip. A surface that is see-through is drawn twice, over
// black and over white (ugfx_unmix()).

// What an item is shown as; zeroed before the caller is asked.
struct uui_desk_item {
    int hidden;               // not on the desktop at all
    const char *label;        // NULL: the file's name, as the view shows names
    const char *icon;         // an icon_get() name; NULL: by its type
    char glyph;               // drawn on a tile when there is no such icon; 0: the name's first letter
    const struct uimg *thumb; // drawn in place of the icon, framed
    int video;                // ...with a play mark
    const struct uimg *peek[2];   // a folder's first pictures, laid over its icon
};

struct uui_fileview_desk {
    // ASKED WHILE DRAWING, for every item: a lookup, never a file read. What it
    // points at is the caller's, good until the next reload.
    void (*item)(void *ctx, int row, const struct ulist_entry *e, struct uui_desk_item *out);
    // The cell saved for the file `name`, 1; and one to save. NULL: none is kept.
    int  (*load_cell)(void *ctx, const char *name, struct icon_cell *out);
    void (*save_cell)(void *ctx, const char *name, struct icon_cell c);
    // Does row a go before row b, among items with no saved cell? NULL: the
    // view's own order.
    int  (*before)(void *ctx, int a, int b);
    // Would a drop of `d` on this row be taken, though it is no folder -- an
    // app, the Recycle Bin? 1; 0 for a row that is no place to drop on, the
    // desktop's ground then; -1 REFUSED, the row lit and the release doing
    // nothing. `says` (empty) may be given the drag image's line for 1 and -1.
    // A folder always takes one. NULL: nothing else does.
    int  (*takes)(void *ctx, int row, const struct uui_drag *d, char *says, int cap);
    void *ctx;
    int auto_arrange;         // packed in order; no cell is loaded or saved

    // --- OWNED ---
    struct icon_place place;  // by row
    int press_x, press_y;     // where the press was: what a drag is measured from
    int carry;                // a drag that began here is on
    int over, dx, dy;         // ...and is over this view, the icons off their cells by this
    int refused;              // drop_row says no
    char says[96];            // what `takes` said of it
    int *scratch;             // rows, for one call at a time
    int scratch_cap;
};

// The cells worked out again: a setting of the caller's changed, or `hidden`
// did. A reload, a new size and the mode do it by themselves.
void uui_fileview_desk_relay(struct uui_fileview *fv);
// Every icon back in order, first cell to last, and saved there -- Sort by.
void uui_fileview_desk_resort(struct uui_fileview *fv);
void uui_fileview_desk_free(struct uui_fileview_desk *d);

// Row's box -- its picture and caption, what a press and a band are tested
// against -- in the view's coordinates; 0 when it is not shown. How many
// caption lines it has.
//
// AN ITEM WITH A `label` IS RENAMED BY IT: the field opens on the label, all of
// it selected, and uui_fileview_take_rename() answers the FILE's name and the
// new label -- for the caller to write where the label came from.
int uui_fileview_desk_box(const struct uui_fileview *fv, int row, int *x, int *y, int *w, int *h);
int uui_fileview_desk_lines(const struct uui_fileview *fv, int row);

#ifdef __cplusplus
}
#endif

#endif
