// Selecting and copying in a Markdown page (ui/uui_markdown.h, "the
// selection"). The page below holds every kind of block, and what Select All
// must hold is written out by hand beside it.
//
// What a broken version would still pass, and what stops it: one that counts
// characters differently while drawing highlights the wrong words with the
// right text on the clipboard, so a drag's highlighted PIXELS are measured
// and must begin and end where the drag did; one that asks a point of the
// unscrolled page passes at the top, so a drag is made after a wheel too; one
// that follows a link after a drag over it passes every copy, so the link
// must stay unfollowed; one that keeps a selection over a changed text copies
// somebody else's bytes, so an edit must drop it.
#include <stdlib.h>
#include <string.h>
#include "keyboard.h"
#include "ui/ugfx.h"
#include "ui/uui_markdown.h"
#include "ui/uui_layout.h"
#include "ui/utheme.h"
#include "uitest.h"

#define W 520
#define H 420

static const char PAGE[] =
    "# Setting *up*\n"
    "- Run `make iso` **first**\n"
    "2. Then `make run`,\n"
    "   and wait\n"
    "\n"
    "\n"
    "A paragraph over\n"
    "two source lines.\n"
    "```sh\n"
    "if x; then\n"
    "\n"
    "    y  z\n"
    "```\n"
    "| Key | Does |\n"
    "|---|---|\n"
    "| F1 | |\n"
    "<details>\n"
    "<summary>More</summary>\n"
    "hidden words\n"
    "</details>\n"
    "last\n"
    "\n";

static const char SHOWN[] =
    "Setting up\n"
    "- Run make iso first\n"
    "2. Then make run, and wait\n"
    "\n"
    "A paragraph over two source lines.\n"
    "if x; then\n"
    "\n"
    "    y  z\n"
    "Key\tDoes\n"
    "F1\t\n"
    "More\n"
    "last";

static struct uui_markdown md;
static struct uui_item g_items[1];
static struct uitest_win win;

static int is_link(void *ctx, const char *w) { (void)ctx; return !strcmp(w, "ping"); }

static const char *selected(void) {
    static char out[4096];
    int a = 0, b = 0;
    if (uui_markdown_has_selection(&md)) uui_edit_range(&md.ed, &a, &b);
    memcpy(out, md.plain ? md.plain + a : "", (size_t)(b - a));
    out[b - a] = '\0';
    return out;
}

static void page(const char *text) {
    uui_markdown_set_text(&md, text, (int)strlen(text));
    uitest_frame(&win);
}

// The highlighted box on screen: 0 when nothing is.
static int lit(int *x0, int *x1, int *y0, int *y1) {
    *x0 = *y0 = 1 << 20;
    *x1 = *y1 = -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if ((uitest_pixel_at(&win, x, y) & 0xFFFFFF) == (UTHEME_SELECTION & 0xFFFFFF)) {
                if (x < *x0) *x0 = x;
                if (x > *x1) *x1 = x;
                if (y < *y0) *y0 = y;
                if (y > *y1) *y1 = y;
            }
    return *x1 >= 0;
}

static void whole_page(void) {
    page(PAGE);
    utest_check(uui_markdown_key(&md, 0x01, KEY_MOD_CTRL), "Ctrl+A is the page's");
    utest_checkf(!strcmp(selected(), SHOWN), "...and holds the page as shown\n        want |%s|\n        got  |%s|", SHOWN,
                 selected());
    // Opened, the fold's words are shown, and the old selection is not kept.
    uitest_frame(&win);
    int ty = md.y - md.scroll + md.fold_row[0].y + md.fold_row[0].h / 2;
    uitest_click_at(&win, md.x + 60, ty);
    utest_check(!uui_markdown_has_selection(&md), "opening a fold drops the selection");
    uitest_frame(&win);
    uui_markdown_select_all(&md);
    utest_check(strstr(selected(), "More\nhidden words\nlast") != NULL, "...and its words are then the page's");
}

static void drags(void) {
    // One line of plain words, whose places are the font's own widths.
    page("alpha beta gamma delta\n");
    int left = md.x + ugfx_char_w(), y = md.y + ugfx_char_h() / 2;
    int a = left + ugfx_text_width("alpha "), b = left + ugfx_text_width("alpha beta gamma");
    uitest_drag_at(&win, a + 1, y, b - 1, y, 8);
    utest_checkf(!strcmp(selected(), "beta gamma"), "a drag over two words selects them (\"%s\")", selected());
    uitest_frame(&win);
    int x0, x1, y0, y1;
    int any = lit(&x0, &x1, &y0, &y1);
    utest_checkf(any && abs(x0 - a) <= 1 && abs(x1 + 1 - b) <= 1, "...and they alone are highlighted (%d..%d, want %d..%d)",
                 x0, x1 + 1, a, b);
    uitest_drag_at(&win, b - 1, y, a + 1, y, 8);
    utest_checkf(!strcmp(selected(), "beta gamma"), "...and dragged backwards too (\"%s\")", selected());
    uitest_click_at(&win, a + 1, y);
    utest_check(!uui_markdown_has_selection(&md), "a click selects nothing");
    utest_check(!uui_markdown_key(&md, 0x03, KEY_MOD_CTRL), "...and Ctrl+C is then not taken");
    uitest_double_click_in(&win, "page", a + ugfx_text_width("bet") - md.x + 2, y - md.y);
    utest_checkf(!strcmp(selected(), "beta"), "a double click takes the word (\"%s\")", selected());

    page("one\n\nto **the** end\n");
    uitest_drag_at(&win, md.x + ugfx_char_w() + 1, md.y + 2, md.x + W / 2, md.y + H - 5, 8);
    utest_checkf(!strcmp(selected(), "one\n\nto the end"), "a drag below the text ends at its end (\"%s\")", selected());
}

static void links(void) {
    char to[UUI_MD_LINK_MAX];
    page("Then `ping` and more words\n");
    utest_check(md.link_n == 1, "the page has its link");
    int x = md.link[0].x, y = md.link[0].y + md.link[0].h / 2, w = md.link[0].w;
    uitest_drag_at(&win, x + 1, y, x + w - 1, y, 6);
    utest_checkf(!strcmp(selected(), "ping") && !uui_markdown_take_link(&md, to, sizeof to),
                 "a drag over a link copies its name and does not follow it (\"%s\")", selected());
    uitest_press_at(&win, x + w / 2, y);
    uitest_motion_at(&win, x + w / 2 + 2, y + 1, 1);
    uitest_release_at(&win, x + w / 2 + 2, y + 1);
    utest_check(uui_markdown_take_link(&md, to, sizeof to) && !strcmp(to, "ping"),
                "a click that trembles two pixels still follows it");
}

static void long_page(void) {
    static char text[20000];
    int n = 0;
    for (int i = 0; i < 300; i++) n += snprintf(text + n, sizeof text - (size_t)n, "row%03d ends here\n\n", i);
    page(text);
    uitest_wheel(&win, "page", -20);
    uitest_frame(&win);
    utest_check(md.scroll > 0, "the page scrolled");
    int mid = md.y + H / 2;
    uitest_double_click_in(&win, "page", ugfx_char_w() + 4, mid - md.y);
    int row = -1, want = (md.scroll + H / 2) / (md.doc_h / 300);
    sscanf(selected(), "row%d", &row);
    utest_checkf(row >= want - 1 && row <= want + 1, "a scrolled page answers for what is on screen (row %d, about %d)",
                 row, want);
    int was = md.scroll;
    uitest_press_at(&win, md.x + ugfx_char_w() + 1, mid);
    uitest_motion_at(&win, md.x + 60, md.y + H + 40, 1);
    utest_checkf(md.scroll == was + 41, "a drag past the bottom edge brings the page along (%d -> %d)", was, md.scroll);
    uitest_release_at(&win, md.x + 60, md.y + H + 40);

    // A word longer than the widget's own buffer is one word still.
    int k = 0;
    for (; k < 300; k++) text[k] = (char)('a' + k % 26);
    text[k] = '\0';
    char *word = strdup(text);
    page(text);
    uui_markdown_select_all(&md);
    utest_checkf(!strcmp(selected(), word), "a 300-letter word is copied without a space in it (%d bytes)",
                 (int)strlen(selected()));
    free(word);
}

static void changed(void) {
    static char text[] = "some words here";
    uui_markdown_set_text(&md, text, (int)strlen(text));
    uitest_frame(&win);
    uui_markdown_select_all(&md);
    memcpy(text, "SOME", 4);
    uui_markdown_set_text_live(&md, text, (int)strlen(text));
    utest_check(!uui_markdown_has_selection(&md), "an edit of the same length drops the selection");
    uui_markdown_select_all(&md);
    utest_checkf(!strcmp(selected(), "SOME words here"), "...and the next one holds the new text (\"%s\")", selected());
    page("");
    uui_markdown_select_all(&md);
    utest_check(!uui_markdown_has_selection(&md), "an empty page has nothing to select");
}

int main(void) {
    uitest_begin("mdselect", "uui_markdown: selecting and copying the page as shown");
    uui_markdown_init(&md);
    uui_markdown_set_links(&md, is_link, 0);
    uui_markdown_ops.set_geometry(&md, 0, 0, W, H);
    g_items[0] = (struct uui_item){ .ops = &uui_markdown_ops, .widget = &md, .name = "page", .id = 1 };
    uitest_window(&win, g_items, 1, NULL, W, H);
    whole_page();
    drags();
    links();
    long_page();
    changed();
    uui_markdown_free(&md);
    uitest_window_free(&win);
    return uitest_end();
}
