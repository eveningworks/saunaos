#ifndef CALC_DISPLAY_H
#define CALC_DISPLAY_H

// The display: the sum in small type above, what is being typed or its
// answer in large type below -- the largest of three sizes that fits.
#include "apps/apps/calculator/calc_engine.h"
#include "apps/apps/calculator/calc_prog.h"
#include "ui/uui_widget.h"

// The size it asks for, from the font: again after a font change.
void calc_display_measure(struct uui_custom *w);
// What it shows, taken from `c` now: call it after every change.
void calc_display_update(const struct calc *c);
void calc_display_update_prog(const struct calc_prog *p);   // ...or from Programmer mode's sum
// A word at the sum's left, the angle unit's; NULL for none. Kept, not copied.
void calc_display_note(const char *note);
// uui_custom's draw.
void calc_display_draw(struct ugfx_surface *s, const struct uui_custom *w);

// What the pad's keys are labelled in, a little larger than the desktop's
// text. Ask again after a font change.
const struct ugfx_font *calc_key_font(void);

// The two lines as shown, for a test.
const char *calc_display_sum(void);
const char *calc_display_text(void);

#endif
