// dossnapui16.h -- the DOS window's snapshots, laid over its picture (dossnapui16.c; the maintainer's
// pick C): the game paused and dimmed, the chosen snapshot large with its time and what can be done
// with it, and the newest DOS16_SNAP_KEEP in a filmstrip beneath (ui/uui_thumbstrip.h).
//
// A VIEW ONLY: it lists the files and says what the person asked for (dos_snapui_key(), the buttons'
// ids); dosapp16.c pauses, saves, restores and deletes.
#ifndef W16_DOSSNAPUI16_H
#define W16_DOSSNAPUI16_H

#include "dossnap16.h"
#include "media/uimg.h"
#include "ui/ugfx.h"
#include "ui/uui_button.h"
#include "ui/uui_thumbstrip.h"

struct dos_snapui {
    int open;
    struct dos16_snap_info *v;  // newest first
    int n;
    struct uimg *im;            // each one's thumbnail as an image (its pixels the info's)
    char (*cap)[48];            // each one's caption: its time, as the locale writes it
    struct uui_thumbstrip strip;
    struct uui_button restore, del, back;
    int x, y, w, h;             // the room it covers
    int px, py, pw, ph;         // the chosen one's picture
    int tx;                     // its words, to the right of the picture
};

enum { SNAPUI_NONE, SNAPUI_MOVED, SNAPUI_RESTORE, SNAPUI_DELETE, SNAPUI_CLOSE, SNAPUI_TAKE };

// The buttons' and the strip's ids, as the window's items carry them.
void dos_snapui_init(struct dos_snapui *u, int id_restore, int id_delete, int id_back);
// The folder's snapshots read again; the one selected stays selected while it is there, else the newest.
void dos_snapui_reload(struct dos_snapui *u, const char *dir);
void dos_snapui_free(struct dos_snapui *u);
void dos_snapui_place(struct dos_snapui *u, int x, int y, int w, int h);
// The dimmed picture, the title, the chosen one and its words: under the buttons and the strip, which
// the window draws as its items.
void dos_snapui_draw(struct dos_snapui *u, struct ugfx_surface *s, const char *prog, int running);
void dos_snapui_select(struct dos_snapui *u, int i);
// The selected snapshot, or NULL.
const struct dos16_snap_info *dos_snapui_current(const struct dos_snapui *u);
// A key while it is open (INPUT_KEY_*, pressed): what it asks for.
int dos_snapui_key(struct dos_snapui *u, int code, unsigned mods);

#endif
