#ifndef DESKLETS_INTERNAL_H
#define DESKLETS_INTERNAL_H

// THE DESKLET HOST (docs/design/desklets-design.md), split by concern:
//   desklets.c     the program: the types, the saved state, adding and removing
//   dk_draw.c      one desklet's pixels: the look, the strip, the two-ground alpha
//   dk_input.c     one desklet's pointer and keys: the strip, the drag, the menu
//   dk_settings.c  its settings dialog
// This header is what they share.
#include "base/udesklet_file.h"
#include "ui/udesklet.h"
#include "ui/ugfx.h"
#include <stdint.h>

struct uapp;
struct uapp_window;

// One saved option: a setting's key and its value, or "look".
struct dk_kv {
    char *key, *val;
};

// The hover strip's buttons, top to bottom.
enum { DK_BTN_MOVE, DK_BTN_RESIZE, DK_BTN_SETTINGS, DK_BTN_REMOVE, DK_BTN_DONE, DK_BTN_COUNT };
// What a held press is doing.
enum { DK_DRAG_NONE, DK_DRAG_MOVE, DK_DRAG_RESIZE, DK_DRAG_PLUGIN };

#define DK_GROUND_KEY 14   // how many values dk_draw() describes a ground by

struct dk {
    int n;                                // its number: `[desklet N]` and its data folder
    const struct udesklet_type *type;
    const struct udesklet_plugin *plugin;
    struct udesklet d;
    struct uapp_window *win;
    int x, y, cw, ch;                     // the CARD on the screen, and its size
    struct dk_kv *kv;
    int nkv;
    unsigned tick_ms;
    uint64_t tick_due;                    // ms, monotonic; 0 = none
    int owed;                             // a redraw asked for while out of sight
    // The strip: in edit mode, beside the card where there is room, its
    // window grown to hold it. HIDDEN FOR A DRAG by not being drawn
    // (dk_strip_shown()): the window keeps its shape, so nothing under the
    // pointer moves, and dk_place() lays it out again when the drag ends.
    int strip, hover_btn, pressed_btn;
    int card_x, card_y, strip_x, strip_y; // the card's and the strip's corners in the window
    int drag, drag_px, drag_py;           // DK_DRAG_*; the press, in SCREEN pixels
    int drag_w0, drag_h0;
    int guides;                           // a resize that snaps: its guide lines shown
    int win_x, win_y, win_w, win_h;       // the window as last asked for
    int cursor;                           // the WIN_CURSOR_* last asked for
    int hover_in;                         // the plugin was last told the pointer is on it
    // dk_draw.c's: the frame on its two grounds, the ground alone under the
    // content on each, and the finished ARGB. `kept`: they hold the last
    // frame, over the ground `ground_of` describes.
    struct ugfx_surface gb, gw, kb, kw, out;
    int kept;
    int32_t ground_of[DK_GROUND_KEY];
    char *setting_buf;                    // host.setting()'s answer
    char *data_dir;
};

extern struct dk **g_dk;
extern int g_ndk;
extern struct udesklet_type *g_types;
extern int g_ntypes;
extern struct uapp *g_app;
// EDIT MODE, the compositor's (WIN_EV_DESKLET_EDIT): while it is on every
// desklet shows its strip and moves; while it is off none does.
extern int g_edit;

// --- desklets.c -----------------------------------------------------------
// The geometry every part agrees on: the margin round the card (its shadow),
// the card's corner, the content's inset, and the strip.
int dk_margin(void);
int dk_radius(void);
int dk_pad(void);
int dk_strip_w(void);                     // the strip and the gap before it
int dk_btn(void);                         // one strip button's side
int dk_strip_h(void);                     // the strip's whole height
// The look it is drawn in now: its own choice, else the desktop's.
int dk_look(const struct dk *k);
const char *dk_get(const struct dk *k, const char *key);   // NULL when unsaved
void dk_set(struct dk *k, const char *key, const char *val);
void dk_save(void);                       // every desklet, to the state file
void dk_place(struct dk *k);              // the window to match x/y/cw/ch and the strip
void dk_set_size(struct dk *k, int cw, int ch);   // the card's new size, the plugin told
void dk_remove(struct dk *k);
struct dk *dk_add(const struct udesklet_type *t, int x, int y);
struct dk *dk_of(struct uapp_window *w);
void dk_redraw(struct dk *k);              // now, or owed until any of it can be seen
// The ink colours for the look, into d.
void dk_apply_look(struct dk *k);

// --- dk_draw.c ------------------------------------------------------------
void dk_draw(struct dk *k, struct ugfx_surface *s);
void dk_draw_free(struct dk *k);
// The card's rect and a strip button's, in WINDOW coordinates.
void dk_card_rect(const struct dk *k, int *x, int *y, int *w, int *h);
int dk_strip_shown(const struct dk *k);
int dk_btn_rect(const struct dk *k, int b, int *x, int *y, int *w, int *h);

// --- dk_input.c -----------------------------------------------------------
void dk_screen(int *w, int *h);           // the screen's size (QUERY_DISPLAY)
void dk_on_press(struct uapp_window *w, int x, int y, unsigned buttons);
void dk_on_motion(struct uapp_window *w, int x, int y, unsigned buttons);
void dk_on_release(struct uapp_window *w, int x, int y, unsigned buttons);
void dk_on_button(struct uapp_window *w, int x, int y, unsigned buttons, int up);
void dk_on_leave(struct uapp_window *w);
void dk_on_key(struct uapp_window *w, int key, unsigned mods);
void dk_on_wheel(struct uapp_window *w, int notches);
void dk_on_focus(struct uapp_window *w, int focused);
void dk_on_placed(struct uapp_window *w, int x, int y);
void dk_on_command(struct uapp *a, int code);
void dk_show_strip(struct dk *k, int on);

// --- dk_settings.c --------------------------------------------------------
void dk_settings_open(struct dk *k);
// The desklet went away: its dialog with it.
void dk_settings_forget(struct dk *k);

#endif // DESKLETS_INTERNAL_H
