#ifndef UUI_TABDRAG_H
#define UUI_TABDRAG_H

#include <stddef.h>
#include "base/utween.h"

#ifdef __cplusplus
extern "C" {
#endif

// A TAB DRAGGED ALONG ITS STRIP to another place, Chrome's and Explorer's
// way: the held tab follows the pointer, the others slide aside, and the
// order changes once, at the drop. The arithmetic only, shared by the two
// strips the desktop has -- ui/uui_tabs.h and the compositor's title-bar
// tabs (toywm/wm_tabdrag.c); each draws its own tabs where this says.
//
// TWO NUMBERS FOR A TAB while a drag lives: its INDEX, in the owner's array,
// which nothing here changes, and its SLOT, where it stands in the order the
// drag shows. uui_tabdrag_drop() reports the move; the owner then makes it in
// its array with uui_tabdrag_moved_index()'s rule, and the two are one again.

// The strip as it stands: `shown` slots from slot `lo` on, the first at
// `x0`, `gap` between two. `total` is every tab, shown or scrolled out.
struct uui_tabdrag_strip {
    int x0, lo, shown, total, gap;
    int (*width)(const void *ctx, int tab);
    const void *ctx;
};

// Where a tab rests, eased toward from where it was drawn. From the strip's
// x0, so a strip that moves takes its tabs along.
struct uui_tabplace { struct utween tw; int placed; };

// All zero is a drag at rest, but for `from`: uui_tabdrag_init().
struct uui_tabdrag {
    int from;       // the tab held, -1 for none
    int to;         // the slot it would land in
    int live;       // past the few pixels a click may tremble
    int press_n, press_x, grab;
    int x;          // the held tab's left edge, from x0
    unsigned slide_ms;
    struct uui_tabplace *at;   // grown on demand, kept for the next drag
    int cap, n;     // n: the tabs `at` speaks of, 0 when nothing slides
};

void uui_tabdrag_init(struct uui_tabdrag *d);

// The button went down on `tab` of `total`, its left edge at `tab_x`. Nothing
// shows until a motion takes it past the slop; a tab that comes or goes from
// here on ends the drag, since `tab` may then be another.
void uui_tabdrag_press(struct uui_tabdrag *d, int tab, int total, int px, int tab_x);
// The pointer is at `px`. 1 while the drag is live: redraw the strip.
int  uui_tabdrag_motion(struct uui_tabdrag *d, const struct uui_tabdrag_strip *s, int px);
// Let go. 1 when it was a drag (not a click), the tab going from index *from
// to *to -- the same number when it came home. It slides into its place from
// where it was held; THE OWNER REORDERS BEFORE ITS NEXT DRAW.
int  uui_tabdrag_drop(struct uui_tabdrag *d, const struct uui_tabdrag_strip *s, int *from, int *to);
// Given up: every tab slides back. 1 when there was a live drag.
int  uui_tabdrag_cancel(struct uui_tabdrag *d, const struct uui_tabdrag_strip *s);
// The tabs changed under it: nothing held, nothing sliding.
void uui_tabdrag_reset(struct uui_tabdrag *d);

// For a draw, which may come between the owner's tabs changing and the drag
// hearing of it: with another `total` than it began with, a drag says nothing.
// The tab being dragged, or -1 -- drawn LAST, over the ones it passes; the
// tab standing in `slot`, and the slot tab `tab` stands in.
int  uui_tabdrag_held(const struct uui_tabdrag *d, int total);
int  uui_tabdrag_tab_at(const struct uui_tabdrag *d, int total, int slot);
int  uui_tabdrag_slot_of(const struct uui_tabdrag *d, int total, int tab);
// Where tab `tab` is drawn, which is its resting place `rest_x` when no drag
// says otherwise.
int  uui_tabdrag_x(const struct uui_tabdrag *d, const struct uui_tabdrag_strip *s, int tab, int rest_x);
// Still easing: another frame is owed.
int  uui_tabdrag_sliding(const struct uui_tabdrag *d);

// Where index `i` is after the tab at `from` moved to `to` -- for whatever
// else an owner keys by a tab's index (the active one, the one before it).
int  uui_tabdrag_moved_index(int i, int from, int to);
// The move itself, on an array of `size`-byte elements.
void uui_tabdrag_move(void *array, size_t size, int from, int to);

#ifdef __cplusplus
}
#endif

#endif
