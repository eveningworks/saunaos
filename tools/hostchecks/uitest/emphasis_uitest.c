// *EMPHASIS* AND ~~STRUCK~~ TEXT in the Markdown view (base/umd.h's
// UMD_WALK_EMPHASIS), first as the walk reports it -- a letter a character,
// against the reading a person would give -- then on the page: in a
// document's FIRST paragraph, and with a fold in a centred column clicked
// where its row is drawn.
#include <stdint.h>
#include <string.h>

#include "uitest.h"
#include "base/umd.h"
#include "ui/uui_markdown.h"

static char g_text[256], g_style[256];
static int g_n;

static void sink(void *ctx, char c, unsigned style) {
    (void)ctx;
    g_text[g_n] = c;
    g_style[g_n++] = style & UMD_STYLE_CODE ? 'c' : style & UMD_STYLE_STRIKE ? 's' : style & UMD_STYLE_BOLD ? 'b'
                     : style & UMD_STYLE_ITALIC ? 'i' : '.';
}

static void walks(unsigned from, const char *md, const char *text, const char *style) {
    unsigned st = from;
    g_n = 0;
    umd_inline_walk_from(md, (int)strlen(md), &st, sink, 0);
    g_text[g_n] = g_style[g_n] = '\0';
    utest_checkf(!strcmp(g_text, text) && !strcmp(g_style, style), "%s |%s| -> |%s| %s (got |%s| %s)",
                 from ? "page" : "terminal", md, text, style, g_text, g_style);
}

static struct uui_markdown m;
static struct uui_item g_items[] = { { .ops = &uui_markdown_ops, .widget = &m, .id = 1, .name = "md" } };
static struct uitest_win win;

static void draw(const char *src, int column) {
    uui_markdown_set_text(&m, src, (int)strlen(src));
    m.column = column;
    uui_markdown_set_geometry(&m, 0, 0, 800, 200);
    uitest_frame(&win);
}

// The leftmost and rightmost dark pixel of the page's first 24 rows.
static void ink(int *l, int *r, int *y) {
    *l = 800; *r = -1; *y = 0;
    for (int j = 0; j < 24; j++)
        for (int i = 0; i < 780; i++) {
            uint32_t c = uitest_pixel_at(&win, i, j);
            if (((c >> 16) & 0xFF) + ((c >> 8) & 0xFF) + (c & 0xFF) > 300) continue;
            if (i < *l) { *l = i; *y = j; }
            if (i > *r) *r = i;
        }
}

int main(void) {
    uitest_begin("emphasis", "emphasis and strikethrough in the Markdown view");
    unsigned P = UMD_WALK_EMPHASIS;
    walks(P, "a *big* c", "a big c", "..iii..");
    walks(P, "~~old~~ new", "old new", "sss....");
    walks(P, "***x*** y", "x y", "b..");
    walks(P, "**a *b* c**", "a b c", "bbbbb");
    walks(P, "SYS_NET_* and FOO_*", "SYS_NET_* and FOO_*", "...................");
    walks(P, "2 * 3 * 4", "2 * 3 * 4", ".........");
    walks(P, "2*3*4", "2*3*4", ".....");
    walks(P, "a *b", "a *b", "....");
    walks(P, "`*a*` *b*", "*a* b", "ccc.i");
    walks(P, "\\*not\\* so", "*not* so", "........");
    walks(P, "*a\\*b* c", "a*b c", "iii..");
    walks(P, "~/x and ~/y", "~/x and ~/y", "...........");
    walks(0, "a *big* ~~c~~", "a *big* ~~c~~", ".............");

    uitest_window(&win, g_items, 1, 0, 800, 200);
    uui_markdown_init(&m);
    int l0, r0, l1, r1, y;
    draw("an odd word here\n", 0);
    ink(&l0, &r0, &y);
    draw("an *odd* word here\n", 0);
    ink(&l1, &r1, &y);
    utest_checkf(r0 > 0 && r1 - r0 < 8 && r0 - r1 < 8,
                 "a document's first paragraph has its emphasis, not its marks (ink to %d, plain %d)", r1, r0);

    const char *fold = "<details>\n<summary>More</summary>\n\nhidden text\n\n</details>\n";
    draw(fold, 300);
    ink(&l1, &r1, &y);
    utest_checkf(l1 > 200, "a column of 300 in 800 is centred (ink from %d)", l1);
    uint32_t was = m.fold_open;
    uitest_click_at(&win, l1 / 2, y + 4);
    utest_check(m.fold_open == was, "a click in the empty margin beside a fold does nothing");
    uitest_click_at(&win, r1 - 2, y + 4);
    utest_check(m.fold_open != was, "a click on the end of its row, where it is drawn, opens it");
    uui_markdown_free(&m);
    uitest_window_free(&win);
    return uitest_end();
}
