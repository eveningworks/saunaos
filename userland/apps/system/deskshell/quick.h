#ifndef DESKSHELL_QUICK_H
#define DESKSHELL_QUICK_H

// QUICK SETTINGS, the desktop shell's card: a header of round buttons (Edit,
// Screenshot, Settings, Lock, Power -- and the battery's charge when there
// is one), CAPSULE TOGGLES in two columns, each its state in words
// (ui/uui_capsule.h) -- network, keyboard layout, remote desktop, the
// on-screen keyboard, transparency -- and the volume and brightness
// sliders. The header's pencil opens an EDIT PAGE in the card's place: a
// row per toggle, dragged into order, switched to show or hide, kept per
// person in `desktop.tray.quick.tiles`. GNOME 43's and Plasma 6's shape,
// picked from mockups 2026-12-15; Do not disturb lives with the
// notifications, not here. Its button on the strip is the compositor's
// (toywm's wm_quick.c).
//
// A TILE'S CHEVRON OPENS ITS CARD AS A PAGE: the card's own code, in this
// card's place, with Quick Settings still up as its parent drawing Back
// over the page's badge (cards.c's table puts it first). A tile and a
// slider act through the card's own entry points (network_toggle(),
// volume_slider(), ...), so a change made here is the one the card shows.

#include <stdint.h>

void wm_quick_init(void);   // at the shell's start: the person's order
void wm_quick_poll(void);   // a setting moved: the order again; rows sliding
int  wm_quick_animating(void);   // the editor's rows are sliding: a frame each refresh

int  wm_quick_is_open(void);
void wm_quick_draw(int mx, int my);
int  wm_quick_click(int mx, int my);
int  wm_quick_hover_at(int mx, int my);
void wm_quick_damage(void);
int  wm_quick_rect(int *x, int *y, int *w, int *h);
void wm_quick_update_press(int mx, int my, uint8_t buttons);
int  wm_quick_key(int key, uint8_t mods);
void wm_quick_close(void);
// Super+A: opens the card, as a click on the group does. 0 when ungrouped
// (`desktop.tray.quick` off), where there is no card to open.
int  wm_quick_open(void);

// For `gui quick --json`: the card, the page shown (0 none), the group
// button, Back, the header's buttons, and each tile and slider where it
// is drawn.
#define WM_QUICK_TILES 5
#define WM_QUICK_BUTTONS 5   // edit, screenshot, settings, lock, power
struct wm_quick_tile_info {
    const char *name;
    char status[64];         // the capsule's second line
    int on, disabled, hidden;
    int x, y, w, h;          // the tile's main part
    int cx, cw;              // its chevron, 0 wide for none
};
struct wm_quick_slider_info {
    const char *name;
    int level, min, max, shown;
    int x, y, w, h;          // the track
    int cx, cy, cs;          // its chevron
};
struct wm_quick_info {
    int open, page;
    const char *page_name;
    int x, y, w, h;
    int bx, by, bw, bh;      // the group button in the tray
    int back_x, back_y, back_s;
    struct wm_quick_tile_info tile[WM_QUICK_TILES];
    struct wm_quick_slider_info slider[2];
    struct { int x, y, s; } btn[WM_QUICK_BUTTONS];   // round, `s` across
    int bat_x, bat_y, bat_w, bat_h;   // the header's charge (0 wide: no battery)
    // THE PERSON'S ORDER (`desktop.tray.quick.tiles`), and the edit page.
    const char *order[WM_QUICK_TILES];
    int order_hidden[WM_QUICK_TILES];
    int editing, esel;
    int eback[3];                     // Back: x, y, size
    int ereset[4];                    // Reset to default
    int erow[WM_QUICK_TILES][4];      // row i, in the order
    int esw[WM_QUICK_TILES][4];       // row i's switch
    int edrawn[WM_QUICK_TILES];       // row i's top as drawn now: held, sliding or at rest
    int eheld;                        // the row a press is carrying, -1 for none
    int eslide_ms;                    // how long a row slides now: 0 with animations off
};
void wm_quick_state(struct wm_quick_info *out);

#endif
