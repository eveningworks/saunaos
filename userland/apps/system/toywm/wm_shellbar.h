#ifndef WM_SHELLBAR_H
#define WM_SHELLBAR_H

#include <stdint.h>

// THE STRIP IS THE DESKTOP SHELL'S (docs/design/deskshell-design.md, "The
// taskbar (stage 4)"): its buttons, its pins and the Start button are laid out
// and drawn by deskshell (taskbar*.c) on one surface the size of the strip's
// band, made by the shell at its start (WIN_DIALOG_SHELL_BAR), placed and
// sized here from the settings the work area is read from, and told to the
// shell (WIN_EV_SHELL_BAR, WIN_EV_SHELL_STRIP). Plasma's panel is a
// layer-shell surface of plasmashell's in the same way. This file is toywm's
// half: the surface, the pointer routed to it, and what its buttons ask for.
//
// **IT IS NEVER IN THE STACK**: kept at the bottom of windows[], WIN_MINIMIZED,
// as Start's surface is while hidden, so every walk of the windows -- the
// stacking, the hit tests, the focus, `gui windows`, the strip's own list --
// passes it. The STRIP draws it (wm_render.c's draw_taskbar(), over the
// ground: glass or the plain bar, a floating panel's corners and shadow) and
// the strip's input paths route the pointer to it: it is drawn where the
// strip is, covered by what covers the strip.
//
// **IT TAKES THE POINTER, NEVER THE FOCUS** (layer-shell's
// keyboard-interactivity none): motion, presses, the wheel and the leave over
// the band reach the shell as over any client's window, but a press raises
// and activates nothing. A popup's grab, the overlays and a side strip's
// inner-edge resize handle are asked first. THE TRAY'S END IS TOYWM'S: from
// tray_left() on, the tray, the clock and the show-desktop strip are drawn
// and hit here, over the ground the shell leaves (its pixels there are alpha
// 0), and the shell is told where that starts.
//
// **WITH NO SHELL THE STRIP IS ITS GROUND** (picked: Windows' strip is gone
// while explorer.exe restarts, and Plasma's while plasmashell does) -- and the
// tray, which is toywm's.

// Over the shell's part of the strip at (mx, my): on the band, before the
// tray, and no fullscreen window covering the strip.
int  wm_shellbar_at(int mx, int my);
// windows[] index of the surface, placed on the band, when it has a frame of
// the band's size to show; -1 for none (the ground alone).
int  wm_shellbar_target(void);

// From the input paths, for a press over the shell's part (`bit`, a
// WIN_MOUSE_BTN_*): delivered, armed so its moves and release follow it, and
// nothing raised. With no surface the ground takes it.
void wm_shellbar_press(int mx, int my, unsigned bit);

// From wm_client.c: windows[idx], just created with WIN_DIALOG_SHELL_BAR, is
// the strip's (renumbers windows[]); a frame of w x h presented (the index).
void wm_shellbar_adopt(int idx);
int  wm_shellbar_presented(int idx, int w, int h);

// Once a frame: where the band is, the strip's metrics, the tray's start, the
// numbers, the pins changed -- each told to the shell when it changes, OWED
// until its inbox takes it.
void wm_shellbar_poll(void);
// From draw_taskbar(), after the ground: the shell's pixels over it.
void wm_shellbar_draw(void);
void wm_shellbar_client_gone(int pid);

// What the strip's buttons ask (WIN_REQ_SHELL_WIN's RECTS, LAUNCH, ORDER,
// PIN_ORDER, MENU, TIP, UNTIP, PEEK, START), from the shell alone.
struct win_shell_rect;
void wm_shellbar_request(int what, uint32_t b, int c, const struct win_shell_rect *r);

// THE BUTTONS' RECTS AS THE SHELL LAST LAID THEM OUT, on the screen: window
// `idx`'s (its group's, or the overflow button's when it is behind it) -- what
// a minimize shrinks toward (wm_anim.h); 0 when the strip has none for it. And
// the Start button's box, 0 before the shell has said.
int  wm_shellbar_button_rect(int idx, int *x, int *y, int *w, int *h);
int  wm_shellbar_start_box(int *x, int *y, int *w, int *h);

// Every frame, from wm.c: the tooltip and the peek the shell asked for, shown
// while the pointer is on the strip (after their delays, wm_tooltip.h,
// wm_peek.h); and a cross-window drag resting on a button raises its window.
void wm_shellbar_hover(int mx, int my, uint8_t buttons);
void wm_shellbar_dnd(int mx, int my, uint8_t buttons);

// Super+N: the shell is asked to act on its Nth button. The pins' store
// changed: the shell reads it again (WIN_SHELL_NEWS_TBPINS).
void wm_shellbar_nth(int n);
void wm_shellbar_pins_changed(void);

// `gui shell`'s "bar": the surface, its rect and whether it shows; and the
// rects as JSON pairs for `gui shell`'s "win" (wm_winview.c). `gui taskbar`'s
// toywm half: each listed window's open_seq and `gui windows` number.
int  wm_shellbar_describe(char *out, int cap);
int  wm_shellbar_rects_describe(char *out, int cap);

#endif
