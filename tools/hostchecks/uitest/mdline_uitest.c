// ONE LINE OF A MARKDOWN PAGE IN SEVERAL FACES (ui/uui_markdown.h): plain, bold,
// italic and code stand on one baseline, and a letter past ASCII is that letter
// in each. The faces are rasterized apart, their cells of different heights, so
// drawn from one top they stand on different rows.
//
// MEASURED BY INK: "HHH" ends exactly on the baseline in every face, so the last
// inked row of each word is where its baseline is. A tinted ground (code's) is
// not ink: only dark pixels count.
#include <stdio.h>
#include <string.h>

#include "uitest.h"
#include "ui/ugfx.h"
#include "ui/uui_markdown.h"

#define W 520
#define H 120

static struct uui_markdown md;
static struct uui_item g_items[] = { { .ops = &uui_markdown_ops, .widget = &md, .name = "page", .id = 1 } };
static struct uitest_win win;

static void page(const char *text) {
    uui_markdown_set_text(&md, text, (int)strlen(text));
    uitest_frame(&win);
}
static int dark(int x, int y) {
    uint32_t c = uitest_pixel_at(&win, x, y);
    return ((c >> 16 & 0xFF) + (c >> 8 & 0xFF) + (c & 0xFF)) < 3 * 110;
}
struct word { int x0, x1, top, bottom; };
// The line's words, split where at least `gap` columns hold no ink.
static int words(struct word *w, int cap, int gap) {
    int n = 0, blank = gap;
    for (int x = 0; x < W; x++) {
        int top = -1, bottom = -1;
        for (int y = 0; y < H; y++) if (dark(x, y)) { if (top < 0) top = y; bottom = y; }
        if (top < 0) { blank++; continue; }
        if (blank >= gap) { if (n == cap) break; w[n++] = (struct word){ x, x, top, bottom }; }
        blank = 0;
        w[n - 1].x1 = x;
        if (top < w[n - 1].top) w[n - 1].top = top;
        if (bottom > w[n - 1].bottom) w[n - 1].bottom = bottom;
    }
    return n;
}

int main(void) {
    uitest_begin("mdline", "a Markdown line in several faces: one baseline, and every letter itself");
    uui_markdown_init(&md);
    uitest_window(&win, g_items, 1, 0, W, H);
    uui_markdown_ops.set_geometry(&md, 0, 0, W, H);

    static const char *const NAME[] = { "plain", "bold", "italic", "code", "struck through" };
    struct word w[6];
    page("HHH **HHH** *HHH* `HHH`\n");
    uitest_keep(&win, "faces");
    int n = words(w, 6, 4);
    utest_checkf(n == 4, "four words on the line (%d)", n);
    for (int i = 1; i < n; i++)
        utest_checkf(w[i].bottom == w[0].bottom, "%s stands where plain does (row %d, plain %d)", NAME[i], w[i].bottom, w[0].bottom);
    page("### HHH `HHH`\n");
    n = words(w, 6, 5);
    utest_checkf(n == 2 && w[0].bottom == w[1].bottom, "in a heading too (%d words, rows %d and %d)", n, w[0].bottom, w[1].bottom);

    // A letter with an accent is not "?", and has ink above the bare one's.
    static const char *const O[] = { "o", "**o**", "*o*", "`o`" };
    static const char *const OE[] = { "\xc3\xb6", "**\xc3\xb6**", "*\xc3\xb6*", "`\xc3\xb6`" };
    static const char *const Q[] = { "?", "**?**", "*?*", "`?`" };
    static uint32_t mark[W * H];
    for (int i = 0; i < 4; i++) {
        struct word a, b;
        page(O[i]);
        int na = words(&a, 1, W);
        page(Q[i]);
        memcpy(mark, win.pixels, sizeof mark);
        page(OE[i]);
        int nb = words(&b, 1, W), same = !memcmp(mark, win.pixels, sizeof mark);
        utest_checkf(na && nb && !same && b.top < a.top && b.bottom == a.bottom,
                     "%s: o with its dots, not a question mark (top %d, bare %d%s)", NAME[i], b.top, a.top, same ? ", a \"?\"" : "");
    }
    uitest_window_free(&win);
    return uitest_end();
}
