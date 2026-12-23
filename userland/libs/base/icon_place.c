// See base/icon_place.h.
#include "base/icon_place.h"
#include "knum.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CELL_MAX 9999   // past any screen: a saved cell beyond it is damage

static const struct icon_cell OFF = { -1, -1 };

static int same(struct icon_cell a, struct icon_cell b) { return a.col == b.col && a.row == b.row; }

int icon_place_begin(struct icon_place *p, int n, int cols, int rows) {
    if (n > p->cap) {
        // Each kept as it lands: a second that fails leaves the first owned.
        struct icon_cell *at = realloc(p->at, (size_t)n * sizeof *at);
        if (at) p->at = at;
        struct icon_cell *home = at ? realloc(p->home, (size_t)n * sizeof *home) : 0;
        if (home) p->home = home;
        if (!home) { p->n = 0; return 0; }
        p->cap = n;
    }
    p->n = n;
    p->cols = cols > 0 ? cols : 1;
    p->rows = rows > 0 ? rows : 1;
    for (int i = 0; i < n; i++) p->at[i] = p->home[i] = OFF;
    return 1;
}

void icon_place_free(struct icon_place *p) {
    free(p->at);
    free(p->home);
    memset(p, 0, sizeof *p);
}

void icon_place_put(struct icon_place *p, int i, int col, int row) {
    p->at[i] = (struct icon_cell){ col, row };
}

static int taken(const struct icon_place *p, struct icon_cell c, int except) {
    for (int i = 0; i < p->n; i++)
        if (i != except && same(p->at[i], c)) return 1;
    return 0;
}

struct icon_cell icon_place_nearest(const struct icon_place *p, int col, int row, int except) {
    struct icon_cell want = { col, row };
    if (!taken(p, want, except)) return want;
    // Past the farther side of the screen there is no ring left to search.
    int far = p->cols > p->rows ? p->cols : p->rows;
    for (int radius = 1; radius <= far; radius++) {
        for (int dr = -radius; dr <= radius; dr++) {
            // The ring alone: its top and bottom rows whole, two cells of each between.
            int step = dr == -radius || dr == radius ? 1 : 2 * radius;
            for (int dc = -radius; dc <= radius; dc += step) {
                struct icon_cell c = { col + dc, row + dr };
                if (c.col < 0 || c.col >= p->cols || c.row < 0 || c.row >= p->rows) continue;
                if (!taken(p, c, except)) return c;
            }
        }
    }
    return want;
}

static int clamp(int v, int n) { return v < 0 ? 0 : v >= n ? n - 1 : v; }

void icon_place_rest(struct icon_place *p, const int *order, int count) {
    // ONE WALK of the cells for all of them: a cell passed over was taken, and
    // nothing here gives one up.
    int slot = 0;
    for (int o = 0; o < count; o++) {
        int i = order[o];
        if (p->at[i].col >= 0) continue;
        struct icon_cell c;
        do {
            c = (struct icon_cell){ slot / p->rows, slot % p->rows };
            slot++;
        } while (taken(p, c, i));
        p->at[i] = c;
    }
    for (int i = 0; i < p->n; i++) {
        struct icon_cell c = p->at[i];
        if (c.col < 0 || (c.col < p->cols && c.row < p->rows)) continue;
        p->at[i] = icon_place_nearest(p, clamp(c.col, p->cols), clamp(c.row, p->rows), i);
        p->home[i] = c;
    }
}

int icon_place_drop(struct icon_place *p, int i, int col, int row, int moved) {
    if (i < 0 || i >= p->n) return 0;   // no memory placed anything
    struct icon_cell c = icon_place_nearest(p, clamp(col, p->cols), clamp(row, p->rows), i);
    if (same(c, p->at[i]) && !(moved && p->home[i].col >= 0)) return 0;
    p->at[i] = c;
    p->home[i] = OFF;
    return 1;
}

// A CELL LIFTED OFF THE GRID, still readable: its column below -1, so that it
// is nobody's while the set is put down. Its own inverse.
static struct icon_cell lifted(struct icon_cell c) { return (struct icon_cell){ -2 - c.col, c.row }; }

void icon_place_drop_set(struct icon_place *p, const int *item, int count, int dcol, int drow) {
    // ALL OF THEM FIRST: one's old cell must not be in the way of another's new one.
    for (int k = 0; k < count; k++) {
        int i = item[k];
        if (i >= p->n || p->at[i].col < 0) continue;
        p->at[i] = lifted(p->at[i]);
        p->home[i] = OFF;
    }
    for (int k = 0; k < count; k++) {
        int i = item[k];
        if (i >= p->n || p->at[i].col > -2) continue;
        struct icon_cell from = lifted(p->at[i]);
        p->at[i] = icon_place_nearest(p, clamp(from.col + dcol, p->cols), clamp(from.row + drow, p->rows), i);
    }
}

void icon_cell_format(char *out, int cap, struct icon_cell c) {
    snprintf(out, (size_t)cap, "%d,%d", c.col, c.row);
}

int icon_cell_parse(const char *s, struct icon_cell *out) {
    const char *comma = strchr(s, ',');
    uint64_t col, row;
    if (!comma || !k_parse_u64_n(s, (size_t)(comma - s), &col) || !k_parse_u64(comma + 1, &row)) return 0;
    if (col > CELL_MAX || row > CELL_MAX) return 0;
    *out = (struct icon_cell){ (int)col, (int)row };
    return 1;
}
