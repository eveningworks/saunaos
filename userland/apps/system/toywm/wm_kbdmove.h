#ifndef WM_KBDMOVE_H
#define WM_KBDMOVE_H

#include <stdint.h>

// A window moved or sized FROM THE KEYBOARD -- the window menu's Move and
// Size, Alt+F7 and Alt+F8 (GNOME's keys), and a self-framed client's own
// control menu (WIN_REQ_MOVE_START with WIN_KBD_MOVE / WIN_KBD_SIZE).
//
// It is the ordinary title-bar drag or edge resize with the button held
// for it: the pointer is put on the caption (or, for a size, in the
// middle, until the first arrow or a motion picks an edge), the arrows
// move the POINTER 8 px a press (1 with Ctrl) and the drag follows, and
// the mouse moves it too with no button down. Enter or a click ends it
// where it is, Esc puts the window back -- Win32's SC_MOVE loop and
// Mutter's, both. Everything a drag shows (live or outline, the snap
// preview) is the drag's own.

// Start one on windows[idx]: `size` 0 moves it, 1 sizes it. 0 when the
// window cannot be (minimized, maximized, fullscreen, a size of a window
// that is not resizable) or another drag is under way.
int wm_kbdmove_start(int idx, int size);

// While one runs, the drag code treats the left button as held.
int wm_kbdmove_holds(void);

// Every tick, before the drag code: ends one whose window went or lost
// the focus, and lets a motion pick a size's edge.
void wm_kbdmove_tick(int mx, int my);

// A size waiting for its edge -- the four-arrow pointer.
int wm_kbdmove_picking(void);

// Its overlay ops (wm_overlay.c): it owns every plain key -- the one
// overlay that swallows what it does not act on, as Win32's move loop
// does -- and the next click; a chord goes on to the shortcuts.
int wm_kbdmove_open(void);
int wm_kbdmove_key(int key, uint8_t mods);
int wm_kbdmove_click(int mx, int my);
void wm_kbdmove_end(void);   // ends it where it is

#endif
