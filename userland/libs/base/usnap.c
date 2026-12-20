// A dragged card's place -- see usnap.h.
#include "base/usnap.h"

// The catching up begins this many times the shortfall from the edge, so
// the card moves at most a quarter faster than the pointer.
#define STRETCH 4

// What to add, `short_by` px short of an edge `dist` away (`dist0` at the press).
static int catch_up(int short_by, int dist, int dist0) {
    int zone = STRETCH * short_by < dist0 ? STRETCH * short_by : dist0;
    if (short_by <= 0 || zone <= 0 || dist >= zone) return 0;
    if (dist < 0) dist = 0;
    return short_by * (zone - dist) / zone;
}

int usnap_reach(int p, int p0, int grab, int len, int lo, int hi) {
    return p - grab + catch_up(grab - (len - 1), hi - 1 - p, hi - 1 - p0)
                    - catch_up(-grab, p - lo, p0 - lo);
}

// --- snapping, an axis at a time ---------------------------------------------

// A gap wider than this many margins is two cards apart, not a spacing.
#define GAP_MARGINS 8

// A rect along an axis (0: x, 1: y) and across it.
struct span { int at, len, cat, clen; };

static struct span span(const struct urect *r, int axis) {
    return axis ? (struct span){ r->y, r->h, r->x, r->w } : (struct span){ r->x, r->w, r->y, r->h };
}

static int beside(const struct span *a, const struct span *b) {   // side by side along the axis
    return a->cat < b->cat + b->clen && b->cat < a->cat + a->clen;
}

// The nearest place offered so far; a tie keeps the first.
struct best { int from, to, reach; };

static int dist(int a, int b) { return a > b ? a - b : b - a; }

static void offer(struct best *b, int to) {
    if (dist(to, b->from) <= b->reach && (b->to == b->from || dist(to, b->from) < dist(b->to, b->from)))
        b->to = to;
}

// Every gap between two other cards, along either axis, offered on each side
// of every card beside `me` -- as the card's START, or its END when `end`.
static void offer_gaps(const struct usnap *s, const struct span *me, int axis, int end, struct best *b) {
    for (int ax = 0; ax < 2; ax++)
        for (int i = 0; i < s->n; i++)
            for (int j = 0; j < s->n; j++) {
                struct span p = span(&s->other[i], ax), q = span(&s->other[j], ax);
                int gap = q.at - (p.at + p.len);
                if (i == j || gap <= 0 || gap > GAP_MARGINS * s->margin || !beside(&p, &q)) continue;
                for (int k = 0; k < s->n; k++) {
                    struct span o = span(&s->other[k], axis);
                    if (!beside(&o, me)) continue;
                    if (end) { offer(b, o.at - gap); continue; }
                    offer(b, o.at + o.len + gap);
                    offer(b, o.at - gap - me->len);
                }
            }
}

static int move_axis(const struct usnap *s, const struct urect *r, int axis) {
    struct span me = span(r, axis), area = span(&s->area, axis);
    struct best b = { me.at, me.at, s->reach };
    for (int i = 0; i < s->n; i++) {
        struct span o = span(&s->other[i], axis);
        offer(&b, o.at);
        offer(&b, o.at + o.len - me.len);
        offer(&b, o.at + (o.len - me.len) / 2);
    }
    offer(&b, area.at + s->margin);
    offer(&b, area.at + area.len - s->margin - me.len);
    offer_gaps(s, &me, axis, 0, &b);
    // BETWEEN TWO: the same gap on both sides.
    for (int i = 0; i < s->n; i++)
        for (int j = 0; j < s->n; j++) {
            struct span p = span(&s->other[i], axis), q = span(&s->other[j], axis);
            int room = q.at - (p.at + p.len) - me.len;
            if (i == j || room <= 0 || room / 2 > GAP_MARGINS * s->margin || !beside(&p, &me) || !beside(&q, &me))
                continue;
            offer(&b, p.at + p.len + room / 2);
        }
    return b.to;
}

void usnap_move(const struct usnap *s, struct urect *r) {
    int x = move_axis(s, r, 0), y = move_axis(s, r, 1);
    r->x = x;
    r->y = y;
}

static int size_axis(const struct usnap *s, const struct urect *r, int axis) {
    struct span me = span(r, axis), area = span(&s->area, axis);
    struct best b = { me.at + me.len, me.at + me.len, s->reach };
    for (int i = 0; i < s->n; i++) {
        struct span o = span(&s->other[i], axis);
        offer(&b, o.at + o.len);
        offer(&b, me.at + o.len);
    }
    offer(&b, area.at + area.len - s->margin);
    offer_gaps(s, &me, axis, 1, &b);
    return b.to - me.at > 0 ? b.to - me.at : me.len;
}

void usnap_size(const struct usnap *s, struct urect *r) {
    int w = size_axis(s, r, 0), h = size_axis(s, r, 1);
    r->w = w;
    r->h = h;
}

// --- the lines ----------------------------------------------------------------

static struct urect along(int axis, int at, int len, int cat, int clen) {
    return axis ? (struct urect){ cat, at, clen, len } : (struct urect){ at, cat, len, clen };
}

enum { START, END, CENTRE, SHARES };

static int shares(const struct span *a, const struct span *b, int which) {
    int start = a->at == b->at, end = a->at + a->len == b->at + b->len;
    if (which == START) return start;
    if (which == END) return end;
    // ONE PIXEL OFF IS CENTRED: an odd width cannot be halved.
    return !start && !end && dist(2 * a->at + a->len, 2 * b->at + b->len) <= 1;
}

int usnap_lines(const struct usnap *s, const struct urect *r, int thick, int over, int sized,
                struct urect out[USNAP_LINES]) {
    int n = 0;
    for (int axis = 0; axis < 2; axis++) {
        struct span me = span(r, axis);
        const int at[SHARES] = { me.at, me.at + me.len - thick, me.at + (me.len - thick) / 2 };
        for (int which = 0; which < SHARES; which++) {
            int lo = me.cat, hi = me.cat + me.clen, any = 0;
            for (int i = 0; i < s->n; i++) {
                struct span o = span(&s->other[i], axis);
                if (!shares(&me, &o, which)) continue;
                any = 1;
                if (o.cat < lo) lo = o.cat;
                if (o.cat + o.clen > hi) hi = o.cat + o.clen;
            }
            if (any) out[n++] = along(axis, at[which], thick, lo - over, hi - lo + 2 * over);
        }
        // THE SAME LENGTH, along the far side of each -- of the nearest such card.
        int near = -1, far = 0;
        for (int i = 0; sized && i < s->n; i++) {
            struct span o = span(&s->other[i], axis);
            int d = dist(o.at, me.at) + dist(o.cat, me.cat);
            if (o.len != me.len || o.at == me.at || (near >= 0 && d >= far)) continue;
            near = i;
            far = d;
        }
        if (near >= 0) {
            struct span o = span(&s->other[near], axis);
            out[n++] = along(axis, me.at, me.len, me.cat + me.clen - thick, thick);
            out[n++] = along(axis, o.at, o.len, o.cat + o.clen - thick, thick);
        }
    }
    return n;
}
