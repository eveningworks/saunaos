// See base/udiff.h.
//
// Lines become numbers first, so the search compares ints. Then: the common
// start and end are set aside, a line the other text has nowhere is a change
// without asking, and Myers' search runs over what is left, from both ends at
// once in linear memory. Last, a change that could stand in several places (a
// brace added among braces) is moved to the one a reader expects.
#include "base/udiff.h"
#include "base/ugrow.h"
#include "base/uutf8.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int udiff_split(struct udiff_text *t, const char *s, size_t n) {
    int cap = 0;
    *t = (struct udiff_text){ 0 };
    for (const char *end = s + n; s < end;) {
        const char *nl = memchr(s, '\n', (size_t)(end - s));
        if (!UGROW(t->line, cap, t->n + 1)) { udiff_free(t); return 0; }
        t->line[t->n++] = (struct udiff_line){ s, (size_t)((nl ? nl : end) - s), 0 };
        t->open_end = !nl;
        s = nl ? nl + 1 : end;
    }
    return 1;
}

void udiff_free(struct udiff_text *t) {
    free(t->line);
    *t = (struct udiff_text){ 0 };
}

// --- lines to numbers ------------------------------------------------------------

// A line read a character at a time as the flags see it, so that equal lines
// give equal streams.
struct reader { const char *p, *end; int flags, open; };

enum { END = -1, NO_NEWLINE = 0x200000, BAD_BYTE = 0x210000 };   // past every character

static int blank(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

static int next(struct reader *r) {
    if (r->flags & (UDIFF_BLANKS | UDIFF_NO_BLANKS)) {
        const char *was = r->p;
        while (r->p < r->end && blank(*r->p)) r->p++;
        if (r->p > was && r->p < r->end && !(r->flags & UDIFF_NO_BLANKS)) return ' ';
    }
    if (r->p == r->end) {
        int open = r->open && !(r->flags & (UDIFF_BLANKS | UDIFF_NO_BLANKS));
        r->open = 0;
        return open ? NO_NEWLINE : END;
    }
    if (!(r->flags & UDIFF_CASE) || !(*r->p & 0x80)) {
        unsigned char c = (unsigned char)*r->p++;
        return r->flags & UDIFF_CASE && c >= 'A' && c <= 'Z' ? c + 32 : c;
    }
    int len, left = r->end - r->p > 4 ? 4 : (int)(r->end - r->p);
    uint32_t c = uutf8_decode(r->p, left, &len);
    int bad = len == 1 ? BAD_BYTE : 0;        // not UTF-8: a byte, never the letter it would be in Latin-1
    r->p += len;
    return bad ? bad + (int)c : (int)uutf8_tolower(c);
}

static struct reader reader(const struct udiff_text *t, int i, int flags) {
    const struct udiff_line *l = &t->line[i];
    return (struct reader){ l->s, l->s + l->len, flags, t->open_end && i == t->n - 1 };
}

static uint64_t hash(struct reader r) {
    uint64_t h = 14695981039346656037u;
    for (int c; (c = next(&r)) != END;) h = (h ^ (uint64_t)c) * 1099511628211u;
    return h ^ h >> 32;
}

static int equal(struct reader a, struct reader b) {
    if (!a.flags && a.open == b.open)
        return a.end - a.p == b.end - b.p && !memcmp(a.p, b.p, (size_t)(a.end - a.p));
    for (int c; (c = next(&a)) == next(&b);) if (c == END) return 1;
    return 0;
}

struct seen { uint64_t hash; const struct udiff_text *t; int line; };

// The two texts' `same`; how many different lines there are, or -1.
static int number(struct udiff_text *side[2], int flags) {
    size_t slots = 16, total = (size_t)side[0]->n + (size_t)side[1]->n;
    while (slots < total * 2) slots *= 2;
    struct seen *table = calloc(slots, sizeof *table);
    if (!table) return -1;
    int count = 0;
    for (int s = 0; s < 2; s++) {
        for (int i = 0; i < side[s]->n; i++) {
            struct reader r = reader(side[s], i, flags);
            uint64_t h = hash(r);
            size_t at = h & (slots - 1);
            while (table[at].t && (table[at].hash != h || !equal(r, reader(table[at].t, table[at].line, flags))))
                at = (at + 1) & (slots - 1);
            if (table[at].t) {
                side[s]->line[i].same = table[at].t->line[table[at].line].same;
            } else {
                table[at] = (struct seen){ h, side[s], i };
                side[s]->line[i].same = count++;
            }
        }
    }
    free(table);
    return count;
}

// --- the search ------------------------------------------------------------------

struct search {
    const int *x, *y;            // the lines looked at, as numbers
    const int *xline, *yline;    // and which lines of the texts they are
    char *xgone, *ynew;          // the answer, by the texts' own lines
    int *forward, *backward;     // how far each diagonal (x - y) has been reached
    int limit;                   // steps before a search settles for a good split
};

// A point on a shortest path from (x0,y0) to (x1,y1), about halfway: both ends
// walk towards each other, one change more each round, until they meet.
static void halfway(const struct search *s, int x0, int y0, int x1, int y1, int *px, int *py) {
    int *f = s->forward, *b = s->backward;
    const int low = x0 - y1, high = x1 - y0, fstart = x0 - y0, bstart = x1 - y1;
    const int odd = (fstart - bstart) & 1;
    int flow = fstart, fhigh = fstart, blow = bstart, bhigh = bstart;
    f[fstart] = x0;
    b[bstart] = x1;
    for (int cost = 1;; cost++) {
        // The next diagonals out, or back in at the box's edge; past it is worse than anything.
        if (flow > low) f[--flow - 1] = -1; else flow++;
        if (fhigh < high) f[++fhigh + 1] = -1; else fhigh--;
        for (int d = fhigh; d >= flow; d -= 2) {
            int x = f[d - 1] < f[d + 1] ? f[d + 1] : f[d - 1] + 1, y = x - d;
            while (x < x1 && y < y1 && s->x[x] == s->y[y]) { x++; y++; }
            f[d] = x;
            if (odd && blow <= d && d <= bhigh && b[d] <= x) { *px = x; *py = y; return; }
        }
        if (blow > low) b[--blow - 1] = INT32_MAX; else blow++;
        if (bhigh < high) b[++bhigh + 1] = INT32_MAX; else bhigh--;
        for (int d = bhigh; d >= blow; d -= 2) {
            int x = b[d - 1] < b[d + 1] ? b[d - 1] : b[d + 1] - 1, y = x - d;
            while (x > x0 && y > y0 && s->x[x - 1] == s->y[y - 1]) { x--; y--; }
            b[d] = x;
            if (!odd && flow <= d && d <= fhigh && x <= f[d]) { *px = x; *py = y; return; }
        }
        if (cost < s->limit) continue;
        // Too far apart to go on: split where either end got furthest.
        int64_t best = -1;
        for (int d = fhigh; d >= flow; d -= 2) {
            int x = f[d] < x1 ? f[d] : x1, y = x - d;
            if (y > y1) { y = y1; x = y + d; }
            int64_t got = (int64_t)(x - x0) + (y - y0);
            if (got > best) { best = got; *px = x; *py = y; }
        }
        for (int d = bhigh; d >= blow; d -= 2) {
            int x = b[d] > x0 ? b[d] : x0, y = x - d;
            if (y < y0) { y = y0; x = y + d; }
            int64_t got = (int64_t)(x1 - x) + (y1 - y);
            if (got > best) { best = got; *px = x; *py = y; }
        }
        return;
    }
}

static void search(const struct search *s, int x0, int y0, int x1, int y1) {
    for (;;) {
        while (x0 < x1 && y0 < y1 && s->x[x0] == s->y[y0]) { x0++; y0++; }
        while (x0 < x1 && y0 < y1 && s->x[x1 - 1] == s->y[y1 - 1]) { x1--; y1--; }
        if (x0 == x1 || y0 == y1) {
            while (x0 < x1) s->xgone[s->xline[x0++]] = 1;
            while (y0 < y1) s->ynew[s->yline[y0++]] = 1;
            return;
        }
        int x = x0, y = y0;
        halfway(s, x0, y0, x1, y1, &x, &y);
        // The smaller part by a call, the larger in this loop: a stack of log2 at most.
        if ((int64_t)(x - x0) + (y - y0) < (int64_t)(x1 - x) + (y1 - y)) {
            search(s, x0, y0, x, y);
            x0 = x;
            y0 = y;
        } else {
            search(s, x, y, x1, y1);
            x1 = x;
            y1 = y;
        }
    }
}

// The lines of `t` from `from` to `to` that the other text has at all; the rest are changes.
static int keep_shared(const struct udiff_text *t, int from, int to, const char *in_other, int *num, int *line, char *changed) {
    int n = 0;
    for (int i = from; i < to; i++) {
        if (!in_other[t->line[i].same]) { changed[i] = 1; continue; }
        num[n] = t->line[i].same;
        line[n++] = i;
    }
    return n;
}

// Marks the changed lines of both. 0: out of memory.
static int mark(const struct udiff_text *a, const struct udiff_text *b, int numbers, char *gone, char *added) {
    int start = 0, ae = a->n, be = b->n;
    while (start < ae && start < be && a->line[start].same == b->line[start].same) start++;
    while (ae > start && be > start && a->line[ae - 1].same == b->line[be - 1].same) { ae--; be--; }
    size_t an = (size_t)(ae - start), bn = (size_t)(be - start), diagonals = an + bn + 3;
    char *has = calloc((size_t)numbers + 1, 2);
    int *mem = malloc((2 * an + 2 * bn + 2 * diagonals) * sizeof *mem);
    int ok = has && mem;
    if (ok) {
        char *in_a = has, *in_b = has + numbers + 1;
        int *x = mem, *xline = x + an, *y = xline + an, *yline = y + bn;
        for (int i = start; i < ae; i++) in_a[a->line[i].same] = 1;
        for (int i = start; i < be; i++) in_b[b->line[i].same] = 1;
        int xn = keep_shared(a, start, ae, in_b, x, xline, gone);
        int yn = keep_shared(b, start, be, in_a, y, yline, added);
        // The square root of the work a full search could take, and GNU's floor for it.
        int limit = 4096;
        while ((int64_t)limit * limit < (int64_t)xn + yn) limit *= 2;
        struct search s = { x, y, xline, yline, gone, added, yline + bn + yn + 1, yline + bn + diagonals + yn + 1, limit };
        search(&s, 0, 0, xn, yn);
    }
    free(has);
    free(mem);
    return ok;
}

// --- the list --------------------------------------------------------------------

// Lines only taken out, or only put in: such a change can move over a line
// equal to the one at its other end, and still say the same.
static int moves(const struct udiff_change *c) { return !c->an != !c->bn; }

static const struct udiff_line *run(const struct udiff_change *c, const struct udiff_text *a, const struct udiff_text *b, int *n) {
    *n = c->an + c->bn;
    return c->an ? a->line + c->a : b->line + c->b;
}

static int move_down(struct udiff_change *c, const struct udiff_text *a, const struct udiff_text *b, int room) {
    int n, by = 0;
    const struct udiff_line *l = run(c, a, b, &n);
    while (by < room && l[by].same == l[by + n].same) by++;
    c->a += by;
    c->b += by;
    return by == room;
}

static int move_up(struct udiff_change *c, const struct udiff_text *a, const struct udiff_text *b, int room) {
    int n, by = 0;
    const struct udiff_line *l = run(c, a, b, &n);
    while (by < room && l[-by - 1].same == l[n - by - 1].same) by++;
    if (by < room) return 0;             // it does not reach the change above, so it stays down
    c->a -= by;
    c->b -= by;
    return 1;
}

static void join(struct udiff_change *c, const struct udiff_change *next) {
    c->an += next->an;
    c->bn += next->bn;
}

// Each change as far down as it goes, one that then touches its neighbour
// joined to it: "a function added", with its own closing brace and not the
// one before.
static int settle(struct udiff_change *c, int n, const struct udiff_text *a, const struct udiff_text *b) {
    int out = 0;
    for (int i = 0; i < n; i++) {
        struct udiff_change now = c[i];
        for (;;) {
            int below = (i + 1 < n ? c[i + 1].a : a->n) - (now.a + now.an);
            if (moves(&now) && move_down(&now, a, b, below) && i + 1 < n) { join(&now, &c[++i]); continue; }
            int above = out ? now.a - (c[out - 1].a + c[out - 1].an) : 0;
            if (!out || !moves(&now) || !move_up(&now, a, b, above)) break;
            struct udiff_change up = c[--out];
            join(&up, &now);
            now = up;
        }
        c[out++] = now;
    }
    return out;
}

int udiff(struct udiff_text *a, struct udiff_text *b, int flags, struct udiff_change **out) {
    struct udiff_text *side[2] = { a, b };
    int n = -1, cap = 0, numbers = number(side, flags);
    *out = 0;
    char *gone = calloc((size_t)a->n + 1, 1), *added = calloc((size_t)b->n + 1, 1);
    if (numbers >= 0 && gone && added && mark(a, b, numbers, gone, added)) {
        n = 0;
        for (int i = 0, j = 0; i < a->n || j < b->n; i++, j++) {
            struct udiff_change c = { i, 0, j, 0 };
            while (gone[i]) { i++; c.an++; }
            while (added[j]) { j++; c.bn++; }
            if (!c.an && !c.bn) continue;
            if (!UGROW(*out, cap, n + 1)) { n = -1; break; }
            (*out)[n++] = c;
        }
        if (n > 0) n = settle(*out, n, a, b);
    }
    if (n < 0) { free(*out); *out = 0; }
    free(gone);
    free(added);
    return n;
}
