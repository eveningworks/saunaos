#ifndef WM_TABDRAG_H
#define WM_TABDRAG_H

#include <stdint.h>
#include "wm_internal.h"
#include "ui/uui_tabdrag.h"

// A TITLE-BAR TAB DRAGGED ALONG ITS BAR (ui/uui_tabdrag.h has the drag
// itself). The compositor shows the order by itself while the button is
// held, so nothing waits on the client, and tells it once, at the drop:
// WIN_TAB_MOVE. A drag of a tab never moves the window -- but for a window's
// only tab, which has nowhere else to go (wm_input.c).

// The button went down on `tab`, which is in the bar, of a window with more.
void wm_tabdrag_begin(struct window *w, int tab, int mx);
// Every tick: the pointer, the release, the bar scrolling under a tab held at
// its end, the slides.
void wm_tabdrag_tick(int mx, uint8_t buttons);
// A tab is held: nothing under the pointer hovers.
int  wm_tabdrag_held(void);
// How soon the bar wants another frame, ms; -1 when nothing moves.
int  wm_tabdrag_wait_ms(void);

// The tab standing in `slot` of w's bar, and where tab `i` is DRAWN.
int  wm_tabdrag_tab_at(const struct window *w, int slot);
int  wm_tabdrag_slot_of(const struct window *w, int i);
int  wm_tabdrag_x(const struct window *w, const struct tab_rects *t, int i);
// The slot the bar must keep in view: the held tab's, else the active one's.
int  wm_tabdrag_keep_slot(const struct window *w);
// The held tab's index, or -1: it is drawn last, over the ones it passes.
int  wm_tabdrag_tab(const struct window *w);

#endif
