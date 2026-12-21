#ifndef DESKSHELL_CALENDAR_CARD_H
#define DESKSHELL_CALENDAR_CARD_H

#include <stdint.h>

// The clock's card: a month grid docked above the clock, a row of the
// tray's cards (cards.c) that the compositor opens on a click on the clock
// and ends on a press outside it (toywm's wm_cards.c). THE CARD IS TWO
// COLUMNS: the notifications (notify_panel.h) on the left, the calendar on
// the right -- GNOME's date menu, picked from mockups 2026-12-15.
//
// WHY THE PANEL OWNS IT RATHER THAN AN APP. Windows 11, GNOME Shell,
// KDE Plasma's digital-clock applet and XFCE's clock plugin all put the
// calendar in a popup the PANEL draws, anchored to the clock -- none of
// them open an application window for it. A glance at the date should
// not cost a process spawn, a title bar and a taskbar button. A
// standalone Calendar app is still a reasonable thing to want later
// (events, a month-at-a-time view); it is not what clicking the clock
// should do.
//
// VIEW-ONLY, WITH NAVIGATION. `<` and `>` page the viewed month and the
// title snaps back to today, which is Plasma's and XFCE's behaviour. A
// day cell is not clickable: there is nothing to select it FOR until
// something stores events, and a highlight that does nothing reads as a
// broken control.
//
// The week's first column is the locale's first weekday
// (`locale.week.start`, else the region's), read again when a setting
// changes.

extern int calendar_open;

// The card table's row (cards.c): opened at TODAY's month when the
// compositor says so, closed with no action (safe when already closed).
void calendar_open_now(void);
void calendar_close(void);

// Adopts the locale's first weekday: at each opening, and when a setting
// changed while it is up.
void calendar_poll_config(void);

// The hovered token -- 1 `<`, 2 `>`, 3 the title, 4 the link, 100+ the
// notifications' column, 0 none -- compared by the table, which draws the
// card again when it moves.
int calendar_hover_at(int mx, int my);
void calendar_damage(void);
// The card's clock, read at each of the table's ticks while it is up
// (cards_tick()) and drawn again when its second turns. The card draws the
// time read HERE, never the RTC at draw time.
void calendar_clock_tick(void);
int calendar_rect(int *x, int *y, int *w, int *h);

void calendar_draw(int mx, int my);

// A press inside the card: pages the month, snaps back to today, opens a
// link, or goes to the notifications' column. Always 1: a press outside is
// the compositor's to answer.
int calendar_handle_click(int mx, int my);
// Esc closes the notifications' durations menu; 0 lets it end the card.
int calendar_key(int key, uint8_t mods);

// The card's live geometry, for its report (`diag start cards calendar`) and
// therefore for tests -- the SAME numbers drawing and hit-testing use,
// so a test cannot be told a different position from the one a click
// would land on (the lesson `gui taskbar` was rewritten for). Valid
// whether or not the card is open, which is what lets a test read the
// clock's own rect and the panel's expected position before opening it.
struct calendar_geom {
    int x, y, w, h;            // the panel
    int header_h;              // the title/arrow row, measured from y
    int prev_x, prev_y, prev_w, prev_h;  // the `<` button
    int next_x, next_y, next_w, next_h;  // the `>` button
    int title_x, title_y, title_w, title_h; // the month/year label -- click = today
    int grid_x, grid_y;        // top-left of the WEEKDAY header row
    int cell_w, cell_h;        // one grid cell; the day rows start at grid_y + cell_h
    int view_year, view_month; // what is on screen (month 1-12), not today
    int first_col;             // which column the 1st of the viewed month lands in
    int days;                  // days in the viewed month
    int today_col, today_row;  // today's cell, or -1/-1 when a different month is shown
    int week_first;            // the first column's weekday, Monday 0 .. Sunday 6
    int week_numbers;          // the locale shows ISO week numbers
    int week_x, week_w;        // their column, left of grid_x (-1 when hidden)
    int card_x, card_y, card_w, card_h;  // the clock card at the top
    int link_x, link_y, link_w, link_h;  // "Date & time settings..." at the foot
    int nf_x, nf_y, nf_w, nf_h;          // the notifications' column, left of the calendar
    int cal_x, cal_w;                    // the calendar's column
};
void calendar_geometry(struct calendar_geom *out);

// Today's date, as the card sees it (local time, per the `timezone`
// setting). Reported by the debug console so a test can compute which
// cell must be highlighted without a second clock of its own.
void calendar_today(int *out_year, int *out_month, int *out_day);

// The viewed month's name, for the debug console -- "August", never a
// number, because that is what the header actually draws.
const char *calendar_month_name(int month);
// "monday" .. "sunday" for a Monday-based weekday, as `gui calendar` says it.
const char *calendar_week_day_name(int mon0);

#endif
