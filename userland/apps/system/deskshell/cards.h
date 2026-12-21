#ifndef DESKSHELL_CARDS_H
#define DESKSHELL_CARDS_H
// The tray's cards in the shell's second window -- see cards.c.
#include "ui/uapp.h"
#include "win_proto.h"

void cards_start(struct uapp *a);          // the window, hidden; every card's first read
int  cards_event(const struct win_event *ev);   // 1 when it was the cards'
void cards_setting_changed(void);
int  cards_next_ms(void);                  // -1 when nothing is waited for
void cards_tick(void);
// `diag start cards NAME`, in screen coordinates; -1 for no such card.
int  cards_report(const char *name, char *out, int cap);
// The card on top and the one the opening was for (WIN_CARD_*), 0 with none up.
int  cards_shows(void);
int  cards_asked(void);
// A w x h card's origin: (0, 0) in the window, or where the compositor docks
// it while a report is answered.
void cards_report_origin(int w, int h, int *x, int *y);
// report_cards.c: the card's report, as `gui NAME --json` gave it.
int  report_card(const char *name, char *out, int cap);
#endif
