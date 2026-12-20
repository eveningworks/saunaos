#ifndef LAYOUT_CARD_H
#define LAYOUT_CARD_H

// The keyboard layouts as a card -- the tray item's, and Quick Settings'
// Keyboard page: a radio row each, the active one marked, a pick switching
// to it, and Keyboard settings.... The list and the active layout are
// kernel settings (system.keyboard.layouts / _layout); a switch SETS the
// active one. The compositor keeps the tray's code, Super+Space's switcher
// and the sign-in screen's list (toywm's layout_popup.c).

#include <stdint.h>

extern int layout_open;

void layout_card_init(void);
void layout_poll(void);       // a setting changed: the list again
void layout_draw(int mx, int my);
int  layout_handle_click(int mx, int my);
int  layout_hover_at(int mx, int my);
int  layout_key(int key, uint8_t mods);
void layout_damage(void);
int  layout_rect(int *x, int *y, int *w, int *h);
void layout_close(void);
void layout_open_page(void);

int  layout_count(void);
int  layout_active(void);
const char *layout_code(int i);
const char *layout_name(int i);   // "English (US)": the code when the names file has none
void layout_next(void);           // Quick Settings' tile: the next layout
int  layout_row_center(int i, int *x, int *y);
int  layout_row_top(int i);
int  layout_button_center(int *x, int *y);

#endif
