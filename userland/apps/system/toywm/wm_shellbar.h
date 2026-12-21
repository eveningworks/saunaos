#ifndef WM_SHELLBAR_H
#define WM_SHELLBAR_H

// THE STRIP'S SURFACE, THE DESKTOP SHELL'S TO DRAW
// (docs/design/deskshell-design.md, "The taskbar (stage 4)"): one surface the
// size of the strip's band, made by the shell at its start
// (WIN_DIALOG_SHELL_BAR), placed and sized here from the settings the work
// area is read from, and told to the shell (WIN_EV_SHELL_BAR). Plasma's panel
// is a layer-shell surface of plasmashell's in the same way.
//
// **IT IS NEVER IN THE STACK**: kept at the bottom of windows[], WIN_MINIMIZED,
// as Start's surface is while hidden, so every walk of the windows -- the
// stacking, the hit tests, the focus, `gui windows`, the strip's own list --
// passes it. The STRIP draws it (wm_render.c's draw_taskbar(), over the
// ground the strip paints: glass or the plain bar, a floating panel's corners
// and shadow) and the strip's input paths route the pointer to it: it is
// drawn where the strip is, covered by what covers the strip.
//
// **IT TAKES THE POINTER, NEVER THE FOCUS** (layer-shell's
// keyboard-interactivity none): motion, presses, the wheel and the leave over
// the band reach the shell as over any client's window, but a press raises
// and activates nothing. A popup's grab, the overlays and a side strip's
// inner-edge resize handle are asked first, as before.
//
// **A SWITCH, OFF BY DEFAULT** (`gui shell bar on|off`, a test lever until the
// strip's contents move over): off, nothing here changes the screen or the
// input. On, the strip draws only its ground and handles nothing on the band;
// the surface goes over the ground, and with no shell there is the ground
// alone (as Windows' strip is gone while explorer.exe restarts).

// The switch, and whether the band is the shell's at (mx, my) right now: on,
// over the band, and no fullscreen window covering the strip.
void wm_shellbar_set(int on);
int  wm_shellbar_on(void);
int  wm_shellbar_at(int mx, int my);
// windows[] index of the surface, placed on the band, when the switch is on
// and it has a frame to show; -1 for none (the ground alone).
int  wm_shellbar_target(void);

// From the input paths, for a press over the band the shell has (`bit`, a
// WIN_MOUSE_BTN_*): delivered, armed so its moves and release follow it, and
// nothing raised. With no surface the ground takes it.
void wm_shellbar_press(int mx, int my, unsigned bit);

// From wm_client.c: windows[idx], just created with WIN_DIALOG_SHELL_BAR, is
// the strip's (renumbers windows[]); a frame of w x h presented (the index).
void wm_shellbar_adopt(int idx);
int  wm_shellbar_presented(int idx, int w, int h);

// Once a frame: where the band is, told to the shell when that changes.
void wm_shellbar_poll(void);
// From draw_taskbar(), after the ground: the shell's pixels over it.
void wm_shellbar_draw(void);
void wm_shellbar_client_gone(int pid);

// `gui shell`'s "bar": the switch, the surface, its rect and whether it shows.
int  wm_shellbar_describe(char *out, int cap);

#endif
