#ifndef UUI_PLACES_H
#define UUI_PLACES_H

#include "ui/uui_sbar.h"
#include "ui/uui_tree.h"
#include <stdint.h>
#include "ui/ugfx.h"

#ifdef __cplusplus
extern "C" {
#endif

// PLACES AND DEVICES: the list down the left of a file window -- named
// folders a person goes to (Home, Documents, ...), then every mounted
// filesystem with how full it is. Explorer's navigation pane, Dolphin's
// Places panel and GTK's sidebar are this list, and a file manager and a
// file chooser that each drew their own would disagree about what
// "Documents" is. The File Manager and uui_filedialog both use it.
//
// **A DEVICE IS A MOUNT, READ FROM THE KERNEL** (QUERY_FSINFO, what `df`
// prints), so a newly mounted disk appears on the next
// uui_places_refresh() with nothing registered. Its name comes from
// where it is mounted: "/" is "System", "/boot" is "Boot", "/tmp" is
// "Temporary", anything else its last component.
//
// Like the path bar it navigates nothing: a click parks the row's path
// for uui_places_take(), and the app goes there.

#define UUI_PLACES_MAX       48   // the Places list (UPINS_MAX) and the mounts
#define UUI_PLACES_LABEL_MAX 24

struct uui_place {
    char label[UUI_PLACES_LABEL_MAX];
    const char *icon;             // icon_get() name
    char *path;                   // OWNED, sized to fit; never NULL in a row
    int device;                   // 1 for a mount, with the fields below
    uint64_t total, used;
    int readonly, persistent;
    // A NETWORK SHARE (QUERY_FS_REMOTE): what its server last said it was
    // doing (USERFS_ST_*), and what it is a share of. Listed after the
    // local devices, under their own caption.
    int remote, state;
    int session;                  // opened for the session: nothing in ~/.config/mounts.d keeps it
    char source[64];
    // On a disk a person can pull (QUERY_FS_REMOVABLE): listed after the
    // local devices, under their own caption, with an Eject.
    int removable;
    char dev[16];                 // the block device ("usb0p1") -- what Eject resolves
    // A DISC IMAGE mounted from a file (QUERY_FS_IMAGE; `source` is the file):
    // a CD drive among the local devices, with an Eject (base/udrive.h).
    int image;
};

struct uui_places {
    int x, y, w, h;
    uint8_t well;            // the theme's frame round that rect (uui_well_take())
    struct uui_place row[UUI_PLACES_MAX];
    int count;
    int places;                   // how many of `row` are places; devices follow
    int removable;                // where the removable devices start (== network: none)
    int network;                  // where the network shares start (== count: none)
    int pinned;                   // the LAST this many places are the Places list (base/upins.h)
    int selected;                 // row, or -1: the one whose path is where you are
    int hot, armed;               // OWNED
    char *taken;                  // OWNED: a navigation, until taken
    int focused;                  // OWNED -- the focus ring's set_focused
    int scroll;                   // PIXELS scrolled off the top, when it overflows; OWNED
    struct uui_sbar sb;           // OWNED: the scrollbar
    uint32_t bg;                  // 0 = derived from the theme at draw
};

void uui_places_init(struct uui_places *p);
// Gives back the rows' paths; init again to rebuild the list.
void uui_places_free(struct uui_places *p);
// The Places list (base/upins.h), in the person's order -- the defaults
// and the pins are one list. `virtual_ok` 0 leaves out Recent and the
// Recycle Bin, which only the File Manager can list. Call before
// uui_places_refresh().
void uui_places_add_pins(struct uui_places *p, int virtual_ok);
// A named folder. Call before uui_places_refresh(), which appends the
// devices after the places.
void uui_places_add(struct uui_places *p, const char *label, const char *icon,
                    const char *path);
// Re-reads the mounts and their free space. Cheap: one query per mount,
// and a network share's numbers are what its server last reported --
// asking never connects to anything.
void uui_places_refresh(struct uui_places *p);
// Highlights the row that IS this directory, or none -- a folder under
// Home is not Home, which is why this is an exact match.
void uui_places_select_path(struct uui_places *p, const char *dir);
// The path a click (or Enter) asked for, allocated (free() it), or NULL
// when none since the last call.
char *uui_places_take(struct uui_places *p);
// Row `i`'s rect, for tests and layout logs; 0 past the end.
int  uui_places_row_rect(const struct uui_places *p, int i, int *x, int *y, int *w, int *h);
// A device's usage colour (its state, through the theme's action roles)
// and a short note for one line ("8.7G free", "read-only", "not kept")
// -- the File Manager's navigation tree draws devices with these. A
// network share's note is its state ("not connected", "sign in").
uint32_t uui_places_bar_colour(const struct uui_place *r);
void uui_places_short_note(const struct uui_place *r, char *out, int cap);

// --- the places column, as a uui_tree ------------------------------------
//
// THE FILE MANAGER'S PLACES COLUMN AND THE FILE CHOOSER'S ARE ONE LOOK, so
// both draw these rows through a uui_tree and these three calls: the
// column's style, a row's node, and which drives are the system's own.

// The column's style: the chrome grey, rounded selection pills, rows a
// little taller than the text with the drives' usage bars under their names,
// icons a touch over the text's height, and the thin overlay scrollbar.
void uui_places_tree_look(struct uui_tree *t);
// Fills `nd` for row `r`: its label and icon, and for a device its note
// ("8.7G free") and usage meter. The node's label points into `r` and its
// note into `note`, the caller's, so both must outlive the node.
void uui_places_tree_node(const struct uui_place *r, struct uui_tree_node *nd,
                          char *note, int note_cap);
// THE SYSTEM'S OWN DRIVES -- the device filesystem and the RAM-backed ones
// (Temporary) -- are not where a person keeps files: 1 for those, which a
// column lists only when asked, as Explorer hides its system partitions.
int uui_places_system_drive(const struct uui_place *r);

struct uui_widget_ops;
extern const struct uui_widget_ops uui_places_ops;

#ifdef __cplusplus
}
#endif

#endif
