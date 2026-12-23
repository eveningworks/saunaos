#ifndef WM_DND_H
#define WM_DND_H
#include <stdint.h>

// Cross-window drag-and-drop, brokered by the compositor -- see wm_dnd.c.
void wm_dnd_start(int pid, uint32_t window, int count);   // WIN_REQ_DRAG_START from a client's window
void wm_dnd_start_desktop(int count);        // a desktop file icon left the desktop
void wm_dnd_end(int pid);                    // WIN_REQ_DRAG_END
void wm_dnd_feedback(int pid, int accepted, int copy, const char *where);   // WIN_REQ_DRAG_FEEDBACK
// The drag image's state for `gui dnd`: 0 when no drag is held.
int  wm_dnd_state(int *count, int *over_pid, const char **chip, const char **icon, int box[4]);
int  wm_dnd_active(void);
// THE SHELL'S DESKTOP IS UNDER EVERY WINDOW, and its toolkit cannot see one on
// top of it: 1 while an icon carried from it is over anything but itself, the
// release's tick too. Its moves and release then go to it as from nowhere.
int  wm_dnd_off_desk(void);
// A drag from it is on: its Esc is its own, whoever has the focus.
int  wm_dnd_from_desk(void);
int  wm_dnd_refused_at(int mx, int my);      // a drop here would be taken by nothing
// Every tick while a button is held, and on the release. After the
// release tick, wm_dnd_took_drop() says whether a window or the
// desktop took the drop -- the desktop's own icon drag reads it to
// leave its icon where it was.
void wm_dnd_motion(int mx, int my, uint8_t buttons);
int  wm_dnd_took_drop(void);
void wm_dnd_draw(int mx, int my);

#endif
