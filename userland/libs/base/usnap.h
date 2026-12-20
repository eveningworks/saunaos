#ifndef ULIB_USNAP_H
#define ULIB_USNAP_H

// A CARD DRAGGED ON THE DESKTOP: where it goes for where the pointer is.
// Pure arithmetic, one axis at a time, so the compositor (which runs a
// desklet's move) and the desklet host (which runs its resize) follow one
// rule, and userland/tests/usnap_test.c drives it with no screen.

#include "base/uregion.h"   // struct urect

#ifdef __cplusplus
extern "C" {
#endif

// A card `len` long, held `grab` px from its start by a pointer pressed at
// `p0` and now at `p`, on a screen [lo, hi): the card's start. HELD FROM
// OUTSIDE ITSELF -- the desklet strip's Move button is beside the card --
// it would stop short of the edge the pointer stops at, so over the last
// stretch it catches up, and meets the edge as the pointer does. Never a
// jump: at `p0` it is where it was.
int usnap_reach(int p, int p0, int grab, int len, int lo, int hi);

// WHAT A CARD SNAPS TO, within `reach` px and the nearest first: the other
// cards' edges and centres (like to like: a left edge to a left edge), a
// `margin` inside `area`, and a gap as wide as one already between two other
// cards. Anywhere else it is free; there is no grid.
struct usnap {
    const struct urect *other;
    int n;
    struct urect area;
    int margin, reach;
};
// The card moved, at its size.
void usnap_move(const struct usnap *s, struct urect *r);
// Its right and bottom edges moved, its corner staying: no centres, and
// another card's width or height as well.
void usnap_size(const struct usnap *s, struct urect *r);

// THE GUIDE LINES for a card where it now is: along each edge or centre it
// shares with another card, from the first card in line to the last and
// `over` px past them, `thick` px wide. With `sized`, a width or height equal
// to another's with no edge shared is a line along both. A gap or a margin
// has none. How many, into out[].
#define USNAP_LINES 10
int usnap_lines(const struct usnap *s, const struct urect *r, int thick, int over, int sized,
                struct urect out[USNAP_LINES]);

#ifdef __cplusplus
}
#endif

#endif // ULIB_USNAP_H
