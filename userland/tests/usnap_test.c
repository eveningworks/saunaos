// base/usnap.h: where a dragged card goes, with no screen.
#include "base/uktest.h"
#include "base/usnap.h"

#define SCREEN 1280
#define LEN 320

// HELD BY ITSELF it goes where the pointer goes, all the way.
static void inside(void) {
    int wrong = 0;
    for (int p = 0; p < SCREEN; p++) wrong += usnap_reach(p, 500, 100, LEN, 0, SCREEN) != p - 100;
    KTEST_ASSERT_EQ(wrong, 0);
}

// HELD FROM BESIDE IT, from every place a press can be: no jump as the drag
// starts, never backwards or in leaps, and at the edge with the pointer.
static void beside(void) {
    int grab = LEN + 22, jumps = 0, back = 0, leaps = 0, shorted = 0;
    for (int p0 = grab; p0 < SCREEN; p0++) {
        int was = usnap_reach(p0, p0, grab, LEN, 0, SCREEN);
        jumps += was != p0 - grab;
        for (int p = p0 + 1; p < SCREEN; p++) {
            int at = usnap_reach(p, p0, grab, LEN, 0, SCREEN);
            back += at < was;
            // A press far enough away: at most a quarter faster than the pointer.
            if (SCREEN - p0 > 4 * 23) leaps += at - was > 2;
            was = at;
        }
        if (p0 < SCREEN - 1) shorted += was + LEN < SCREEN;
    }
    KTEST_ASSERT_EQ(jumps, 0);
    KTEST_ASSERT_EQ(back, 0);
    KTEST_ASSERT_EQ(leaps, 0);
    KTEST_ASSERT_EQ(shorted, 0);
}

// The strip on the LEFT is the same thing mirrored.
static void mirrored(void) {
    int wrong = 0;
    for (int p0 = 23; p0 < 900; p0 += 7)
        for (int p = 0; p < SCREEN; p += 3) {
            int l = usnap_reach(p, p0, -23, LEN, 0, SCREEN);
            int r = usnap_reach(SCREEN - 1 - p, SCREEN - 1 - p0, LEN - 1 + 23, LEN, 0, SCREEN);
            wrong += l != SCREEN - LEN - r;
        }
    KTEST_ASSERT_EQ(wrong, 0);
    KTEST_ASSERT(usnap_reach(0, 400, -23, LEN, 0, SCREEN) <= 0);
}

// The mockups' desktop: a Clock, a System 52 px under it, a Note dragged.
static const struct urect CARDS[] = { { 860, 70, 320, 128 }, { 860, 250, 320, 200 } };
static const struct usnap DESK = { CARDS, 2, { 0, 0, SCREEN, 672 }, 16, 8 };

static int same(struct urect r, int x, int y, int w, int h) {
    return r.x == x && r.y == y && r.w == w && r.h == h;
}

static struct urect moved(const struct usnap *s, int x, int y) {
    struct urect r = { x, y, 240, 200 };
    usnap_move(s, &r);
    return r;
}

static struct urect sized(int x, int y, int w, int h) {
    struct urect r = { x, y, w, h };
    usnap_size(&DESK, &r);
    return r;
}

static void move_snaps(void) {
    KTEST_ASSERT(same(moved(&DESK, 571, 254), 568, 250, 240, 200));   // the Clock's gap, System's top
    KTEST_ASSERT(same(moved(&DESK, 852, 560), 860, 560, 240, 200));   // a left edge, just in reach
    KTEST_ASSERT(same(moved(&DESK, 851, 560), 851, 560, 240, 200));   // ...and just out of it
    KTEST_ASSERT(same(moved(&DESK, 935, 560), 940, 560, 240, 200));   // a right edge
    KTEST_ASSERT(same(moved(&DESK, 903, 560), 900, 560, 240, 200));   // the centre
    KTEST_ASSERT(same(moved(&DESK, 1030, 560), 1024, 560, 240, 200)); // the margin at the right
    KTEST_ASSERT(same(moved(&DESK, 300, 460), 300, 456, 240, 200));   // ...and over the taskbar
    KTEST_ASSERT(same(moved(&DESK, 300, 500), 300, 500, 240, 200));   // free
    KTEST_ASSERT(same(moved(&DESK, 1, 560), 1, 560, 240, 200));       // flush with the edge is free too
}

static void between(void) {
    const struct urect two[] = { { 0, 100, 200, 100 }, { 540, 100, 200, 100 } };
    struct usnap s = { two, 2, { 0, 0, SCREEN, 672 }, 16, 8 };
    KTEST_ASSERT_EQ(moved(&s, 246, 120).x, 250);   // 50 on each side
    KTEST_ASSERT_EQ(moved(&s, 246, 320).x, 246);   // not in their row
}

static void size_snaps(void) {
    KTEST_ASSERT(same(sized(568, 250, 236, 195), 568, 250, 240, 200));   // the gap, System's bottom
    KTEST_ASSERT(same(sized(100, 500, 316, 100), 100, 500, 320, 100));   // another's width
    KTEST_ASSERT(same(sized(100, 500, 300, 160), 100, 500, 300, 156));   // the margin
    KTEST_ASSERT(same(sized(100, 500, 300, 100), 100, 500, 300, 100));   // free
}

static void lines(void) {
    struct urect l[USNAP_LINES], r = { 568, 250, 240, 200 };
    KTEST_ASSERT_EQ(usnap_lines(&DESK, &r, 1, 10, 0, l), 2);   // top and bottom; none for the gap
    KTEST_ASSERT(same(l[0], 558, 250, 632, 1));
    KTEST_ASSERT(same(l[1], 558, 449, 632, 1));
    r = (struct urect){ 900, 560, 240, 100 };
    KTEST_ASSERT_EQ(usnap_lines(&DESK, &r, 1, 10, 0, l), 1);   // one centre, through all three
    KTEST_ASSERT(same(l[0], 1019, 60, 1, 610));
    r = (struct urect){ 100, 500, 320, 100 };
    KTEST_ASSERT_EQ(usnap_lines(&DESK, &r, 1, 10, 0, l), 0);
    KTEST_ASSERT_EQ(usnap_lines(&DESK, &r, 1, 10, 1, l), 2);   // a width, along both
    KTEST_ASSERT(same(l[0], 100, 599, 320, 1));
    KTEST_ASSERT(same(l[1], 860, 449, 320, 1));
    r = (struct urect){ 1024, 560, 240, 60 };
    KTEST_ASSERT_EQ(usnap_lines(&DESK, &r, 1, 10, 1, l), 0);   // a margin has none
}

static const struct uktest_case CASES[] = {
    { "held by itself it follows the pointer", inside },
    { "held from beside it reaches the edge, without a jump", beside },
    { "the strip on the left is the same, mirrored", mirrored },
    { "moved, it snaps to edges, centres, margins and gaps", move_snaps },
    { "between two it finds the middle", between },
    { "resized, it snaps to edges, sizes, margins and gaps", size_snaps },
    { "the guide lines join what is in line", lines },
};

int main(void) {
    utest_begin("usnap_test", "where a dragged card goes", 0);
    uktest_run(CASES, (int)(sizeof CASES / sizeof CASES[0]));
    return utest_end();
}
