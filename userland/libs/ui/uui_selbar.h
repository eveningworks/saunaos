#ifndef UUI_SELBAR_H
#define UUI_SELBAR_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_tip.h"

#ifdef __cplusplus
extern "C" {
#endif

// uui_selbar -- A FLOATING SELECTION BAR: while something is selected, a
// capsule card bottom-centre over the content saying how many ("2
// selected", an accent pill), what can be done with them (an icon in its
// action role's colour and a word, each a button) and a close button that
// lets go of the selection. GNOME Photos' selection mode, OneDrive's and
// Google Photos' on the web; the File Manager's, and any view that
// selects things (Image Viewer's strip, Paint's layers) can hold one.
//
// THE ACTIONS ARE THE APP'S COMMANDS, as a toolbar's are (ui/uui_toolbar.h):
// a `code` each, greyed through the SAME `item_flags(code)` the menus ask,
// a commit PARKED for uui_selbar_take_code(). The close button commits
// `clear_code`. The app decides what a code does.
//
// IT FLOATS: the app places it over a box (uui_selbar_place()) and
// declares its item AFTER the view it covers, with UUI_FLOATING, so a
// click on it never reaches the view and the view's hover does not light
// beneath it (ui/uui_route.h). The view keeps uui_selbar_room() of empty
// space under its last row, or that row could never be scrolled clear.
//
// OPAQUE AND STILL: an outline in the popup border's role over a soft
// shadow of a few stacked translucent capsules -- no blur pass, no
// animation. Shown only
// while `count` > 0; uui_selbar_set_count() says when the card changed,
// so the app repaints only its rect (uui_selbar_rect()).
//
// Keyboard: with focus, Left/Right walk the enabled buttons, Enter or
// Space commits, Esc commits `clear_code`. Tooltips ride the app's tick
// (uui_selbar_tick()), as the toolbar's do.

struct uui_selbar_action {
    const char *icon;    // icon_get() name; NULL for none
    const char *label;   // the word beside it
    const char *tip;     // the tooltip, its key in it ("Delete (Del)"); NULL for none
    int code;            // committed on a click; the item_flags key
    // THE ICON'S COLOUR: a small number is a theme ACTION ROLE (enum
    // utheme_action -- Delete is UTHEME_ACT_DANGER), else 0xAARRGGBB; 0 the
    // icon's own ink.
    uint32_t tint;
};

struct uui_selbar {
    int x, y, w, h;      // the card, from uui_selbar_place() or set_geometry

    const struct uui_selbar_action *actions;   // caller-owned
    int count;           // of actions
    int clear_code;      // what the close button commits
    // Asked per action, every draw and hit; UUI_MI_DISABLED greys it.
    // NULL: every action is live.
    unsigned (*item_flags)(int code);

    int selected;        // what the pill says; 0 hides the card
    char label[32];      // OWNED: "2 selected"
    char detail[32];     // OWNED: after the count in the pill ("64.1 KB"), "" for none

    int hot, armed;      // hovered / pressed button (count = the close), -1; OWNED
    int focused, key_at; // OWNED: focus, and the button the keys are on
    int committed;       // OWNED: the parked code, or -1
    int dmg_all;         // OWNED: the last hover took down a tip drawn in the window
    struct uui_tip tip;  // OWNED
};

void uui_selbar_init(struct uui_selbar *b, const struct uui_selbar_action *actions, int count,
                     int clear_code);
// The actions, swapped as what is selected changes (the Recycle Bin's are
// Restore and Delete permanently). Resets hover and keys.
void uui_selbar_set_actions(struct uui_selbar *b, const struct uui_selbar_action *actions,
                            int count);
// How many are selected; 1 when the card's look changed (shown, hidden, or
// a new number) and its rect wants a repaint.
int  uui_selbar_set_count(struct uui_selbar *b, int n);
// What the pill says after the count -- "2 selected \xc2\xb7 1.2 MB", the
// selection's size (GNOME Files' "N items selected (size)") -- copied;
// NULL or "" for none. 1 when it changed. Too narrow a card drops it
// before the actions lose their words.
int  uui_selbar_set_detail(struct uui_selbar *b, const char *detail);
// The pill's words as drawn now, the detail in or not, for a test or a log.
void uui_selbar_pill_text(const struct uui_selbar *b, char *out, int cap);
// The card's size: as wide as its content, at most `max_w`.
void uui_selbar_natural_size(const struct uui_selbar *b, int *out_w, int *out_h);
// Bottom-centre over the box (x, y, w, h), clear of its bottom edge.
void uui_selbar_place(struct uui_selbar *b, int x, int y, int w, int h);
// The room under a view's last row that lets it scroll clear of the card.
int  uui_selbar_room(void);
// The card plus its shadow -- what to repaint when it changes. 0 when hidden.
int  uui_selbar_rect(const struct uui_selbar *b, int *x, int *y, int *w, int *h);
// Button i's rect: 0..count-1 the actions, count the close, -1 the pill.
// 0 when hidden or past the end -- or when it did not fit the card.
int  uui_selbar_item_rect(const struct uui_selbar *b, int i, int *x, int *y, int *w, int *h);
// The parked commit, or -1; taken once.
int  uui_selbar_take_code(struct uui_selbar *b);
// Tooltips: 1 when one came up or went down. Call from on_tick.
int  uui_selbar_tick(struct uui_selbar *b);

struct uui_widget_ops;
extern const struct uui_widget_ops uui_selbar_ops;

#ifdef __cplusplus
}
#endif

#endif
