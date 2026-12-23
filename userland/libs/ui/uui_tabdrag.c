// A tab dragged along its strip. See ui/uui_tabdrag.h.
#include "ui/uui_tabdrag.h"
#include "base/ugrow.h"
#include "ui/ugfx.h"
#include "ui/uui_anim.h"
#include <string.h>

#define SLOP     (ugfx_px(4))
#define SLIDE_MS 120

void uui_tabdrag_init(struct uui_tabdrag *d) {
    memset(d, 0, sizeof *d);
    d->from = -1;
}

void uui_tabdrag_reset(struct uui_tabdrag *d) {
    d->from = -1;
    d->live = d->n = 0;
}

int uui_tabdrag_moved_index(int i, int from, int to) {
    if (i == from) return to;
    if (from < to && i > from && i <= to) return i - 1;
    if (to < from && i >= to && i < from) return i + 1;
    return i;
}

void uui_tabdrag_move(void *array, size_t size, int from, int to) {
    char *a = array, small[64];
    // By swapping neighbours, so no element size needs a buffer of its own.
    for (int step = to > from ? 1 : -1; from != to; from += step) {
        char *p = a + (size_t)from * size, *q = a + (size_t)(from + step) * size;
        for (size_t k = 0; k < size; k += sizeof small) {
            size_t n = size - k < sizeof small ? size - k : sizeof small;
            memcpy(small, p + k, n);
            memcpy(p + k, q + k, n);
            memcpy(q + k, small, n);
        }
    }
}

int uui_tabdrag_held(const struct uui_tabdrag *d, int total) { return d->live && d->n == total ? d->from : -1; }

int uui_tabdrag_slot_of(const struct uui_tabdrag *d, int total, int tab) {
    return uui_tabdrag_held(d, total) >= 0 ? uui_tabdrag_moved_index(tab, d->from, d->to) : tab;
}

int uui_tabdrag_tab_at(const struct uui_tabdrag *d, int total, int slot) {
    return uui_tabdrag_held(d, total) >= 0 ? uui_tabdrag_moved_index(slot, d->to, d->from) : slot;   // the way back
}

static int width(const struct uui_tabdrag_strip *s, int tab) { return s->width(s->ctx, tab); }

static int moving(const struct uui_tabplace *p, unsigned long long now) {
    return p->placed && p->tw.active && now < p->tw.t0_ns + p->tw.dur_ns;
}

static int value(const struct uui_tabplace *p) {
    struct utween t = p->tw;   // a draw asks, and changes nothing
    return utween_value(&t, uui_anim_now_ns());
}

// Every shown tab's resting place in the order the drag shows, one that
// changed sliding there. A tab just scrolled into view starts where it is.
static void place(struct uui_tabdrag *d, const struct uui_tabdrag_strip *s) {
    unsigned long long now = uui_anim_now_ns();
    int x = 0, slot = s->lo;
    for (int i = 0; i < d->n; i++) d->at[i].placed <<= 1;   // bit 1: was shown, bit 0: is
    for (; slot < s->lo + s->shown && slot < d->n; slot++) {
        int tab = uui_tabdrag_tab_at(d, d->n, slot);
        struct uui_tabplace *p = &d->at[tab];
        if (!(p->placed & 2)) utween_start(&p->tw, x, x, 0, now);
        else if (p->tw.to != x) utween_start(&p->tw, value(p), x, d->slide_ms, now);
        p->placed |= 1;
        x += width(s, tab) + s->gap;
    }
    for (int i = 0; i < d->n; i++) d->at[i].placed &= 1;
}

void uui_tabdrag_press(struct uui_tabdrag *d, int tab, int total, int px, int tab_x) {
    uui_tabdrag_reset(d);
    d->press_n = total;
    d->from = d->to = tab;
    d->press_x = px;
    d->grab = px - tab_x;
}

static int go_live(struct uui_tabdrag *d, const struct uui_tabdrag_strip *s) {
    if (d->from >= s->total || !UGROW(d->at, d->cap, s->total)) { uui_tabdrag_reset(d); return 0; }
    memset(d->at, 0, (size_t)s->total * sizeof *d->at);
    d->n = s->total;
    d->slide_ms = uui_anim_ms(SLIDE_MS);
    d->live = 1;
    place(d, s);
    return 1;
}

int uui_tabdrag_motion(struct uui_tabdrag *d, const struct uui_tabdrag_strip *s, int px) {
    if (d->from < 0) return 0;
    if (!d->live && s->total != d->press_n) { uui_tabdrag_reset(d); return 0; }
    if (!d->live) {
        int dx = px - d->press_x;
        if ((dx < 0 ? -dx : dx) < SLOP || s->total < 2 || !go_live(d, s)) return 0;
    }
    if (d->n != s->total) { uui_tabdrag_reset(d); return 1; }
    // THE PLACE IS A FUNCTION OF WHERE THE TAB IS HELD, not of the way there:
    // past the middle of a neighbour (laid out without the held one), it
    // takes that neighbour's place. `x` is clamped to the strip's shown part.
    int x = px - d->grab - s->x0, end = 0, to = s->lo;
    for (int k = s->lo; k < s->lo + s->shown - 1; k++)
        end += width(s, k < d->from ? k : k + 1) + s->gap;
    if (x > end) x = end;
    if (x < 0) x = 0;
    for (int k = s->lo, at = 0; k < s->lo + s->shown - 1; k++) {
        int w = width(s, k < d->from ? k : k + 1);
        if (x > at + w / 2) to = k + 1;
        at += w + s->gap;
    }
    d->x = x;
    d->to = to;
    place(d, s);
    return 1;
}

int uui_tabdrag_drop(struct uui_tabdrag *d, const struct uui_tabdrag_strip *s, int *from, int *to) {
    int was_live = d->live, f = d->from, t = d->to;
    if (!was_live || d->n != s->total) { uui_tabdrag_reset(d); return 0; }
    *from = f;
    *to = t;
    // The held tab eases home from under the pointer; `at` takes the new order.
    int home = 0;
    for (int slot = s->lo; slot < t; slot++) home += width(s, uui_tabdrag_tab_at(d, d->n, slot)) + s->gap;
    utween_start(&d->at[f].tw, d->x, home, d->slide_ms, uui_anim_now_ns());
    d->at[f].placed = 1;
    uui_tabdrag_move(d->at, sizeof *d->at, f, t);
    d->from = -1;
    d->live = 0;
    return 1;
}

int uui_tabdrag_cancel(struct uui_tabdrag *d, const struct uui_tabdrag_strip *s) {
    if (!d->live || d->n != s->total) { uui_tabdrag_reset(d); return 0; }
    d->to = d->from;
    place(d, s);
    int from, to;
    return uui_tabdrag_drop(d, s, &from, &to);
}

int uui_tabdrag_x(const struct uui_tabdrag *d, const struct uui_tabdrag_strip *s, int tab, int rest_x) {
    if (tab >= 0 && tab == uui_tabdrag_held(d, s->total)) return s->x0 + d->x;
    if (d->n != s->total || tab < 0 || tab >= d->n || !d->at[tab].placed) return rest_x;
    // Settled, the owner's own layout speaks: a resize since moved it.
    if (!d->live && !moving(&d->at[tab], uui_anim_now_ns())) return rest_x;
    return s->x0 + value(&d->at[tab]);
}

int uui_tabdrag_sliding(const struct uui_tabdrag *d) {
    unsigned long long now = uui_anim_now_ns();
    for (int i = 0; i < d->n; i++) if (moving(&d->at[i], now)) return 1;
    return 0;
}
