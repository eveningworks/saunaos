#ifndef DESKSHELL_START_CASCADE_H
#define DESKSHELL_START_CASCADE_H
// START AS A MENU OF MENUS (`desktop.start.layout` = menu), Windows 95's: a
// column of large rows on Start's own window -- Programs, Documents, Settings,
// Find, Help, Lock, Shut Down -- each list a submenu beside it, and the
// applications one level further in, by folder. A theme may give the column a
// band down its side (ui/ustyle.h's `start.side`).
//
// THE COLUMN IS DRAWN HERE, THE SUBMENUS ARE THE TOOLKIT'S (ui/uui_menubar.h),
// each a popup of Start's window, whose events arrive in the window's own
// coordinates -- so a point to the right of the column is in a submenu.
//
// start_menu.c calls all of this, and only while the column is what Start
// shows: a letter typed, or Find, turns it into the panel's search
// (start_menu.c's `g_find`), and none of this runs until Esc.
#include <stdint.h>

struct ugfx_surface;
struct gui_app;
struct win_shell_ground;

void start_cascade_opened(int power);   // the rows, built anew; 0: no Lock among them
void start_cascade_closed(void);
void start_cascade_warm(void);
void start_cascade_settings_read(void);   // the settings index came in under an open menu          // every picture, and Documents' list read ahead
void start_cascade_size(int room, int *w, int *h, int *row_h);   // `room`: the tallest it may be

void start_cascade_draw(struct ugfx_surface *s, int clear, uint32_t ground);
void start_cascade_draw_submenus(struct ugfx_surface *s);
void start_cascade_ground(struct win_shell_ground *g);

void start_cascade_hover(int x, int y);
void start_cascade_press(int x, int y);
void start_cascade_release(int x, int y);
int  start_cascade_wheel(int notches);
int  start_cascade_key(int key);        // 0: not a key of a menu's, so the search's
void start_cascade_update(void);        // a submenu opens once the pointer has rested
int  start_cascade_next_ms(void);
const struct gui_app *start_cascade_app(int x, int y);   // the application under the pointer

// For the report: the column's row `n`, 0 past the end; and the submenus.
int start_cascade_row(int n, const char **label, int *x, int *y, int *w, int *h, int *hot, int *submenu);
int start_cascade_report(char *out, int cap);
#endif
