#ifndef DESKSHELL_NOTIFY_PANEL_H
#define DESKSHELL_NOTIFY_PANEL_H
// THE CLOCK CARD'S LEFT COLUMN: the notification history newest first with
// Clear all, Do not disturb as a capsule (ui/uui_capsule.h) whose chevron
// opens the durations, and the link to Settings. calendar_card.c owns the card
// and hands this the column's rect and its foot band's height.
//
// THE HISTORY IS THE COMPOSITOR'S (toywm's wm_notify.c): this draws what it
// publishes (base/unotifyview.h), read when the card opens and when the
// compositor says it changed, and asks for every change with
// WIN_REQ_SHELL_NOTIFY -- a row's x shows it gone once the compositor has
// dropped it, never before.
#include <stdint.h>

int  notify_panel_w(void);
void notify_panel_opened(void);   // the history read again, hover and menu cleared
void notify_panel_closed(void);
void notify_panel_changed(void);  // WIN_SHELL_NEWS_NOTIFY: read it again
// The clock's mark (tray.c): unread rows and Do not disturb -- the history read
// again, unless the card is `open` and read it at the news.
void notify_panel_counts(int open, int *unread, int *dnd);
void notify_panel_draw(int x, int y, int w, int h, int foot_h);
// 1 when the press was the column's (or dismissed its menu).
int  notify_panel_click(int x, int y, int w, int h, int foot_h, int mx, int my);
int  notify_panel_hover(int x, int y, int w, int h, int foot_h, int mx, int my);
int  notify_panel_key(int key);   // Esc closes the durations menu first
int  notify_panel_menu_open(void);

// For `diag start cards notify`, in the coordinates calendar_geometry() gives
// (the rect below is the column's): Do not disturb's body and chevron, Clear
// all, the durations menu (its first row; three of them), and the history
// newest first, each row where it is drawn (zeros when not).
struct notify_panel_row_info {
    uint32_t id;
    const char *app, *title, *body;
    int x, y, w, h;
    int cx, cy, cs;          // the row's x, drawn while it is hovered
};
struct notify_panel_info {
    int sw[4], chev[4], clear[4], menu[4];
    int dnd, count;
};
// Fills *out and up to `max` rows; `open`: the card is up, so rows are drawn.
int notify_panel_state(int x, int y, int w, int h, int foot_h, int open, struct notify_panel_info *out,
                       struct notify_panel_row_info *rows, int max);
#endif
