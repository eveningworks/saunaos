#ifndef DESKSHELL_TOASTS_H
#define DESKSHELL_TOASTS_H

#include "ui/uapp.h"

// THE POP-UPS IN THE CORNER (docs/design/deskshell-design.md, stage 3b):
// each card toywm publishes (base/unotifyview.h) drawn on a passive surface
// of its own. toywm keeps the cards, places the surfaces and takes the clicks;
// this only draws, a picture card's picture decoded off the loop.

void toasts_start(struct uapp *a);
// WIN_SHELL_NEWS_TOASTS and the setting changes; 1 when the event was its.
int  toasts_event(const struct win_event *ev);
void toasts_setting_changed(void);
// What moves by itself (a timeout line, a countdown): when to tick, -1 never.
int  toasts_next_ms(void);
void toasts_tick(void);

#endif
