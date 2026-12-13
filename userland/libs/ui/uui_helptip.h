#ifndef UUI_HELPTIP_H
#define UUI_HELPTIP_H

// uui_helptip -- A ? THAT EXPLAINS A SETTING: a small round ? drawn after
// its caption, and on a click a bubble under it -- the setting's name in
// bold, then a few plain sentences -- that a press anywhere else, Esc or a
// second click on the ? takes down. KDE's contextual help button (Kirigami's
// ContextualHelpButton) and Windows 11's info flyout; the ? lights in the
// accent while its bubble is up.
//
// ONE BUBBLE AT A TIME FOR ITS OWNER, each ? named by a `key` the owner
// picks (a row's index). The owner draws the buttons where its captions
// are, hit-tests them (uui_helptip_size() square), and calls
// uui_helptip_press() on a press over one and uui_helptip_release() on the
// release. THE BUBBLE IS A WIDGET (uui_helptip_ops, an item of the owner's
// router with no rect of its own): while it is up its OVERLAY takes every
// press first, as an open dropdown's list does -- one on the bubble reaches
// nothing under it, one anywhere else takes it down and is taken with it
// -- and the router's overlay pass draws it.
//
// It is a GRABBING popup surface (uui_popup.h), so a press in another
// window takes it down too; without a popup provider it is drawn in the
// window under the ? instead.

#include "ui/ugfx.h"
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

struct uui_helptip {
    int key;               // the ? whose bubble is up; -1 none
    int armed;             // the ? pressed, waiting for its release; -1 none
    int dismissed;         // the ? whose bubble the compositor took down at this press; -1 none
    int popup;             // the bubble's surface, or 0 (drawn in the window)
    int ax, ay, aw, ah;    // the ? it hangs from, in window content coordinates
    int bx, by, bw, bh;    // the bubble, in the same coordinates (a press on it is its own)
    const char *title, *text;   // the owner's, kept while it is up
};

void uui_helptip_init(struct uui_helptip *h);
// The ? button's side, in pixels: a circle a little shorter than a line of text.
int  uui_helptip_size(void);
// A ? with its top-left at (x, y), lit while its bubble is up.
void uui_helptip_draw_button(struct ugfx_surface *s, const struct uui_helptip *h, int key, int x, int y);
// A press on ? `key`: armed for the release. A press on the ? whose bubble
// is up closes it, and its release does not open it again.
void uui_helptip_press(struct uui_helptip *h, int key);
// The release, over ? `key` (-1: over none): the armed ? opens its bubble
// under (ax, ay, aw, ah) with `title` and `text`, which must outlive it.
// 1 when something changed -- a redraw.
int  uui_helptip_release(struct uui_helptip *h, int key, int ax, int ay, int aw, int ah, const char *title,
                         const char *text);
void uui_helptip_close(struct uui_helptip *h);
// Esc closes an open bubble: 1 when it took the key.
int  uui_helptip_key(struct uui_helptip *h, int key);
// The bubble, if one is up: into its popup surface, or into `s` under its ?
// (the ops' draw_overlay).
void uui_helptip_draw(struct ugfx_surface *s, const struct uui_helptip *h);

extern const struct uui_widget_ops uui_helptip_ops;

#ifdef __cplusplus
}
#endif

#endif
