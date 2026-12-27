#ifndef UUI_FILEINFO_H
#define UUI_FILEINFO_H

// uui_fileinfo -- a file's preview and facts, or a mounted volume's,
// drawn from a struct ufileinfo (media/ufileinfo.h) or a struct uvolinfo
// (net/uvolinfo.h), in CARDS (the maintainer's A, 2026-12-27):
// a dark BAND with its picture or icon, its name and one line about it;
// under it a card of facts, each said once; for a folder "What takes the
// space"; and the app's own cards, a line each that says how things are
// and opens in place. Properties shows all of it; the File Manager's
// details pane the COMPACT form -- the band and the card of facts.
//
// A VOLUME'S FIRST CARD IS HOW FULL IT IS: used and free over a bar that is
// the whole disk, its largest folders in colour when they were counted, a
// row each. A disc image has none: it is always full.
//
// TALLER THAN ITS RECT, IT SCROLLS (the wheel, ui/uui_sbar.h's bar), and
// a card opened near the bottom scrolls itself into view.
//
// SLOTS are how an app puts its own controls inside: a row of the facts
// or an opened card reserves the room, and uui_fileinfo_slot_rect() says
// where it is -- 0 while its card is shut or wholly scrolled away. A slot
// partly in view is reported; the app hides each control that is not
// inside the widget.

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uambient.h"
#include "ui/uui_sbar.h"
#include "media/ufileinfo.h"
#include "net/uvolinfo.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UUI_FI_CARDS  6
#define UUI_FI_ROWS   14
#define UUI_FI_VALUE  96
#define UUI_FI_SHARES 4                 // of a folder's own folders; then a row for the rest

enum { UUI_FI_FACTS, UUI_FI_SPACE, UUI_FI_FOLD };

struct uui_fi_card {
    int kind;
    char title[24];                 // a FOLD's
    const char *icon;               // ...and its icon_get() name
    char note[UUI_FI_VALUE];        // ...what it says while shut, and beside the title
    int open;
    int slot_id, slot_h;            // a FOLD's room for the app's controls; the FACTS' first row, `slot_label` before it
    const char *slot_label;
    int nrows;                      // the FACTS'
    char key[UUI_FI_ROWS][16];
    char val[UUI_FI_ROWS][UUI_FI_VALUE];
};

struct uui_fileinfo {
    int x, y, w, h;
    const struct ufileinfo *fi;     // caller-owned; a volume's: its folder walk, or NULL
    const struct uvolinfo *vi;      // caller-owned; NULL for a file or folder
    const struct uimg *preview;     // caller-owned picture, or NULL
    int compact;
    int renames;                    // the name is a control: uui_fileinfo_take_rename()
    int naming;                     // the app's field stands over the name, which is not drawn
    const char *name, *icon;        // the band's; the facts' own
    char subtitle[96];
    uint32_t dot;                   // a share's state, before the subtitle; 0 none
    struct uui_fi_card card[UUI_FI_CARDS];
    int ncard;
    struct ufi_share share[UUI_FI_SHARES];
    int nshare, nfolders;           // `nfolders`: how many there are to share it out among
    unsigned long long rest;
    // OWNED
    int hot, armed;                 // the part under the pointer / pressed; -1 none
    int toggled, renamed, picked;
    char pressed[64];               // the share a press began on: they change places while the count runs
    int scroll;
    struct uui_sbar bar;
    struct uambient amb;            // the band's colours, from the picture
    const struct uimg *amb_for;
};

void uui_fileinfo_init(struct uui_fileinfo *w);
// Rebuild the cards from `fi` (and the summary line). A card keeps
// whether it was open, matched by title; slots set before are kept.
void uui_fileinfo_set(struct uui_fileinfo *w, const struct ufileinfo *fi);
// The same for a volume. `walk`, a load of its mount point with UFI_WALK,
// gives the folders that fill it; NULL shows used and free alone.
void uui_fileinfo_set_volume(struct uui_fileinfo *w, const struct uvolinfo *vi, const struct ufileinfo *walk);
// The facts' first row for a control of the app's, `label` before it.
void uui_fileinfo_slot_row(struct uui_fileinfo *w, const char *label, int id);
// A card that opens, with `h` for the app's controls. 0, or -1 when there is no room.
int  uui_fileinfo_slot(struct uui_fileinfo *w, const char *title, const char *icon, int id, int h);
void uui_fileinfo_note(struct uui_fileinfo *w, const char *title, const char *note);
int  uui_fileinfo_slot_rect(const struct uui_fileinfo *w, int id, int *x, int *y, int *ww, int *hh);
// The height everything needs at `width` -- a window sizes itself by it.
int  uui_fileinfo_height(const struct uui_fileinfo *w, int width);
// A row's height in the cards, for the app's own rows; and the hairline between two, in the card's ground.
int  uui_fileinfo_row_h(const struct uui_fileinfo *w);
uint32_t uui_fileinfo_line(void);
// The thumbnail size (longest edge) that fills the picture's place at
// `width` for this picture's shape -- what to ask uthumb_get() for.
int  uui_fileinfo_preview_px(const struct uui_fileinfo *w, int width);
void uui_fileinfo_scroll(struct uui_fileinfo *w, int by);     // px, down; no further than there is
int  uui_fileinfo_take_toggle(struct uui_fileinfo *w);
int  uui_fileinfo_take_rename(struct uui_fileinfo *w);        // the name was clicked
int  uui_fileinfo_take_share(struct uui_fileinfo *w);         // a folder's row was: into `share`, or -1
// Where the name is, and as far to the right as a field over it may go; 0 out of view.
int  uui_fileinfo_name_rect(const struct uui_fileinfo *w, int *x, int *y, int *ww, int *hh);
// A card's heading's rect, and a folder's row's, for a test to click; 0 when there is none in view.
int  uui_fileinfo_header_rect(const struct uui_fileinfo *w, const char *title, int *x, int *y, int *ww, int *hh);
int  uui_fileinfo_share_rect(const struct uui_fileinfo *w, int i, int *x, int *y, int *ww, int *hh);
// The bar of what takes the space, for a test to sample; 0 when there is none in view.
int  uui_fileinfo_bar_rect(const struct uui_fileinfo *w, int *x, int *y, int *ww, int *hh);

void uui_fileinfo_natural_size(const struct uui_fileinfo *w, int *out_w, int *out_h);
void uui_fileinfo_set_geometry(struct uui_fileinfo *w, int x, int y, int width, int height);
void uui_fileinfo_draw(struct ugfx_surface *s, const struct uui_fileinfo *w);

struct uui_widget_ops;
extern const struct uui_widget_ops uui_fileinfo_ops;

#ifdef __cplusplus
}
#endif

#endif
