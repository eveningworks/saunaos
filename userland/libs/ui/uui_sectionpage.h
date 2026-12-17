#ifndef UUI_SECTIONPAGE_H
#define UUI_SECTIONPAGE_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_seek.h"

#ifdef __cplusplus
extern "C" {
#endif

// uui_sectionpage -- A FOLDER SHOWN AS A PAGE: a big title with a muted
// note beside it ("Home  /home/user"), then captioned SECTIONS -- tiles
// (an icon, a name, a muted line under it: "Music / 1 item") and rows (a
// thumbnail or icon, a name and up to three muted cells, the last
// right-aligned) -- then the caption of the listing that follows, or one
// muted line in its place when the listing is empty.
//
// **IT IS A uui_fileview's HEAD, NOT A WIDGET OF ITS OWN** (the view's
// `head`): drawn above the icon grid, scrolled with it by the view's one
// scroll offset, so the files under it keep every behaviour of the
// listing -- the band, the marks, the menu, drag and drop -- with no
// second scroll owner and no copy of the grid. The view routes a press,
// a hover and a key here when they fall on the page; arrows walk the
// sections and step on into the grid, Tab goes section to section, and
// type-ahead looks through the tiles and the files as one list.
//
// THE PAGE STORES NO STRINGS: what an item says is asked when it is drawn
// (uui_table's cell shape), so the caller's data changes under it freely
// and a count that lands later is drawn the next frame. Coordinates
// below are PAGE-RELATIVE (0,0 its top-left), at the width it is laid
// out at.

#define UUI_SECTIONPAGE_MAX 4   // the page's own shape: a few kinds of thing, not data

enum uui_section_kind { UUI_SECTION_TILES, UUI_SECTION_ROWS };

struct uui_section_def {
    int kind;                 // enum uui_section_kind
    const char *caption;      // the caller's; "Folders"
    int count;                // items in it; a section of none takes no room
    // ITS ITEMS ARE SOMEONE ELSE'S: a uui_fileview's folder rows laid out as
    // tiles. Their selection, marks and hover are the owner's, drawn from
    // the `lit` answer to uui_sectionpage_draw() and never from the page's
    // own sel/hov; the owner keeps `count` and the page's sel in step.
    int external;
};

// What lights an external item (uui_sectionpage_draw()'s `lit`).
enum {
    UUI_SECTIONPAGE_LIT_SEL   = 1,   // selected or marked: the soft fill and edge
    UUI_SECTIONPAGE_LIT_FOCUS = 2,   // ...and the keyboard's: the edge in the full accent
    UUI_SECTIONPAGE_LIT_HOVER = 4,
    UUI_SECTIONPAGE_LIT_FADED = 8,   // a staged cut: the art washed halfway out
};

struct uimg;
struct ugfx_surface;
struct uui_sectionpage {
    const char *title, *note;           // the caller's: "Home", "/home/user"
    struct uui_section_def sec[UUI_SECTIONPAGE_MAX];
    int nsec;
    // What follows the page (the listing): its caption, and the muted line
    // drawn under it instead when `tail_empty_on` -- "Files kept directly in
    // ... show here". NULL: no caption.
    const char *tail_caption, *tail_empty;
    int tail_empty_on;

    // An item's words: field 0 its name; a tile's field 1 the line under it,
    // a row's fields 1..3 its cells (3 right-aligned). Required.
    void (*text)(void *ctx, int sec, int item, int field, char *out, int cap);
    // Its icon_get() name, and a READY thumbnail or NULL -- a LOOKUP, never a
    // decode (uui_fileview_thumb_fn's rule). `thumb` may be NULL.
    const char *(*icon)(void *ctx, int sec, int item);
    const struct uimg *(*thumb)(void *ctx, int sec, int item, int px);
    // What activating it opens, allocated (the caller of activate frees it),
    // and whether it is a folder; NULL: nothing.
    char *(*path)(void *ctx, int sec, int item, int *is_dir);
    void *ctx;

    // --- state, OWNED -------------------------------------------------------
    int sel_sec, sel_item;     // the selected item, -1 none
    int hov_sec, hov_item;     // under the pointer, -1 none
    int press_sec, press_item; // pressed, until the release
    int last_sec, last_item;   // the last click, for a double
    unsigned long last_tick;
    struct uui_seek seek;
};

void uui_sectionpage_init(struct uui_sectionpage *p);
// Forget the selection, the hover and the clicks -- a page shown afresh.
void uui_sectionpage_reset(struct uui_sectionpage *p);

// The page's height at width `w`, the listing's caption (or empty line) included.
int  uui_sectionpage_height(const struct uui_sectionpage *p, int w);
// Item (sec, item)'s rect; 0 when there is no such item.
int  uui_sectionpage_item_rect(const struct uui_sectionpage *p, int w, int sec, int item,
                               int *x, int *y, int *iw, int *ih);
// The item at (x, y), 1 with `sec`/`item`; 0 on the page's empty space.
int  uui_sectionpage_item_at(const struct uui_sectionpage *p, int w, int x, int y, int *sec, int *item);
// Tile columns at `w` (the arrows' Up and Down step by it).
int  uui_sectionpage_tile_cols(const struct uui_sectionpage *p, int w);
// A tile's name line, where an in-place rename's field goes; 0 when
// (sec, item) is no tile.
int  uui_sectionpage_label_rect(const struct uui_sectionpage *p, int w, int sec, int item,
                                int *x, int *y, int *lw, int *lh);

// Paint at (x, y), `w` wide, over `bg`. `sel_live` 0 draws no selection
// (the listing has it); `focused` gives the selected item the focus edge.
// `lit` (NULL: none) answers UUI_SECTIONPAGE_LIT_* for an EXTERNAL section's
// item, with `lit_ctx`.
void uui_sectionpage_draw(struct ugfx_surface *s, const struct uui_sectionpage *p, int x, int y, int w,
                          uint32_t bg, int sel_live, int focused,
                          int (*lit)(const void *lit_ctx, int sec, int item), const void *lit_ctx);
// Everything an item's lighting changes, page-relative: its rect, and for a
// row the hairlines above and below it, which a lit row hides.
int  uui_sectionpage_paint_rect(const struct uui_sectionpage *p, int w, int sec, int item,
                                int *x, int *y, int *pw, int *ph);

// The pointer at (x, y), or UUI_NOWHERE: 1 when the hovered item changed,
// with the rect to repaint (both items' paint rects) in `*dx..*dh`,
// page-relative.
int  uui_sectionpage_hover(struct uui_sectionpage *p, int w, int x, int y,
                           int *dx, int *dy, int *dw, int *dh);

// 1 when (sec, item) is an item; it becomes the selection.
int  uui_sectionpage_select(struct uui_sectionpage *p, int sec, int item);
// The selection still names an item (a count may have shrunk under it).
int  uui_sectionpage_has_sel(const struct uui_sectionpage *p);
// Items before the listing, all sections together, and a flat index's
// (sec, item) -- the order the arrows walk and type-ahead searches.
int  uui_sectionpage_count(const struct uui_sectionpage *p);
int  uui_sectionpage_flat(const struct uui_sectionpage *p, int sec, int item);
int  uui_sectionpage_unflat(const struct uui_sectionpage *p, int flat, int *sec, int *item);

// An arrow, Home or Tab on the page's selection: 1 moved; 0 nowhere to go;
// UUI_SECTIONPAGE_PAST when it steps past the last item (Down, Right, Tab)
// -- into the listing, the caller's to do.
#define UUI_SECTIONPAGE_PAST 2
int  uui_sectionpage_key(struct uui_sectionpage *p, int w, int key);

#ifdef __cplusplus
}
#endif

#endif
