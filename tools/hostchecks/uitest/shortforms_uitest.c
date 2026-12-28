// THE TOOLKIT'S SHORT FORMS say what the long ones do: UUI_ITEM(),
// uui_button_set(), text in another font, centred and right-aligned text,
// uui_ask().
//
// Each is held to the long form it replaces, pixel for pixel or field for
// field, not to a picture of its own. What a broken version would still
// pass, and what stops it: a font put back wrongly draws THIS line right
// and the next one wrong, so the font is read afterwards; centred text one
// that ignored `x` passes at x = 0, so the box starts elsewhere; text wider
// than its box must start at the box, not to its left, so one is drawn.
#include <stdlib.h>
#include <string.h>

#include "uitest.h"
#include "ui/uui_button.h"
#include "ui/uui_label.h"
#include "ui/uui_msgbox.h"
#include "ui/utheme.h"

enum { W = 260, H = 40, BOX_X = 30, BOX_W = 180 };
#define INK 0x203040u
#define GROUND 0xF0F0F0u

static uint32_t *g_px[2];

static struct ugfx_surface fresh(int which) {
    struct ugfx_surface s = ugfx_surface_for_pixels(g_px[which], W, H);
    ugfx_fill(&s, GROUND);
    return s;
}
static int same(void) { return !memcmp(g_px[0], g_px[1], (size_t)(W * H) * 4); }

// The columns the ink spans.
static void ink(int which, int *from, int *to) {
    *from = W;
    *to = -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if ((g_px[which][y * W + x] & 0xFFFFFF) != GROUND) {
                if (x < *from) *from = x;
                if (x > *to) *to = x;
            }
}

static void items(void) {
    static struct uui_button b;
    static struct uui_label l;
    static struct uui_item arr[] = {
        UUI_ITEM(button, b, "ok", .id = 7, .flags = UUI_FILL_W),
        UUI_ITEM(label, l, 0),
    };
    utest_check(arr[0].ops == &uui_button_ops && arr[0].widget == &b && !strcmp(arr[0].name, "ok") &&
                arr[0].id == 7 && arr[0].flags == UUI_FILL_W && !arr[0].hidden, "UUI_ITEM() fills the item, other fields and all");
    utest_check(arr[1].ops == &uui_label_ops && arr[1].widget == &l && !arr[1].name && !arr[1].id, "...and one with no name has none");
}

static void buttons(void) {
    struct uui_button a, b;
    memset(&a, 0xAA, sizeof a);
    memset(&b, 0xAA, sizeof b);
    uui_button_init(&a, 0, 0, 0, 0, "OK", UUI_ROLE(control_bg), UUI_ROLE(text), 3);
    uui_button_set(&b, "OK", 3);
    utest_check(!memcmp(&a, &b, sizeof a), "uui_button_set() is the plain uui_button_init()");
    uui_button_init(&a, 0, 0, 0, 0, "OK", UUI_ROLE(accent), UUI_ROLE(accent_text), 3);
    uui_button_set_default(&b, 1);
    utest_check(!memcmp(&a, &b, sizeof a), "...and made the default, the accent one");
}

static void fonts(void) {
    const struct ugfx_font *bold = ugfx_font_session(UGFX_FONT_BOLD), *before = ugfx_font_current();
    const char *t = "Properties";
    struct ugfx_surface s = fresh(0);
    ugfx_set_font(bold);
    ugfx_draw_string_elided(&s, 10, 8, W - 20, t, INK, GROUND);
    int bw = ugfx_text_width(t);
    ugfx_set_font(before);
    int rw = ugfx_text_width(t);
    s = fresh(1);
    ugfx_draw_string_font(&s, bold, 10, 8, W - 20, t, INK, GROUND);
    utest_check(same(), "ugfx_draw_string_font() draws what selecting the font did");
    utest_check(ugfx_font_current() == before, "...and puts the old font back");
    utest_check(ugfx_text_width_font(bold, t) == bw && bw != rw, "ugfx_text_width_font() is the width in that font, not this one");
    utest_check(ugfx_font_current() == before, "...the old font back again");

    // A box down to nothing, and below: the ".." mark is wider than the last ones.
    int stray = 0, a, b;
    for (int w = 40; w >= -6; w--) {
        s = fresh(0);
        ugfx_draw_string_font(&s, bold, BOX_X, 8, w, t, INK, GROUND);
        ink(0, &a, &b);
        if (b >= 0 && (a < BOX_X - 1 || b > BOX_X + (w > 0 ? w : 0))) stray++;
    }
    utest_check(!stray, "a title in a box too narrow for its mark stays inside the box");
}

static void aligned(void) {
    const char *t = "Hello";
    int tw = ugfx_text_width(t), a, b, c, d;
    struct ugfx_surface s = fresh(0);
    ugfx_draw_string(&s, BOX_X + (BOX_W - tw) / 2, 8, t, INK, GROUND);
    s = fresh(1);
    int fitted = ugfx_draw_string_centred(&s, BOX_X, 8, BOX_W, t, INK, GROUND);
    utest_check(fitted && same(), "centred: where the sum by hand put it");

    s = fresh(0);
    ugfx_draw_string(&s, BOX_X + BOX_W - tw, 8, t, INK, GROUND);
    s = fresh(1);
    fitted = ugfx_draw_string_right(&s, BOX_X, 8, BOX_W, t, INK, GROUND);
    utest_check(fitted && same(), "right: against the box's end");

    const char *wide = "A line a good deal wider than the box it is given to stand in";
    s = fresh(0);
    fitted = ugfx_draw_string_centred(&s, BOX_X, 8, BOX_W, wide, INK, GROUND);
    ink(0, &a, &b);
    s = fresh(1);
    fitted += ugfx_draw_string_right(&s, BOX_X, 8, BOX_W, wide, INK, GROUND);
    ink(1, &c, &d);
    utest_check(!fitted && a >= BOX_X - 1 && b < BOX_X + BOX_W && c >= BOX_X - 1 && d < BOX_X + BOX_W,
                "text too wide stays inside its box, either way");
}

// --- the question ---------------------------------------------------------------

static int g_say, g_heard, g_shown_ok;

static int answer(void *ctx, const struct uui_msgbox *m) {
    (void)ctx;
    g_shown_ok = !strcmp(m->title, "Delete") && !strcmp(m->message, "Delete it?") && m->count == 2 &&
                 !strcmp(m->buttons[0].label, "Delete") && m->buttons[0].code == 1 && m->buttons[0].flags == UUI_MSGBOX_RETURN &&
                 !strcmp(m->buttons[1].label, "Cancel") && m->buttons[1].code == 0 && m->buttons[1].flags == UUI_MSGBOX_ESCAPE;
    return g_say;
}
static void done(void *ctx, int code) { *(int *)ctx = code; }

static void question(void) {
    uui_msgbox_answer_with(answer, 0);
    g_say = 1;
    g_heard = -5;
    utest_check(uui_ask(0, "Delete it?", "Delete", done, &g_heard) && g_shown_ok, "uui_ask(): the verb on Enter, Cancel on Esc");
    utest_check(g_heard == 1, "...yes is 1");
    g_say = 0;
    uui_ask(0, "Delete it?", "Delete", done, &g_heard);
    utest_check(g_heard == 0, "...and Cancel is 0");
    uui_msgbox_answer_with(0, 0);
}

int main(void) {
    uitest_begin("shortforms", "the short forms do what the long ones did");
    for (int i = 0; i < 2; i++) g_px[i] = malloc((size_t)(W * H) * 4);
    items();
    buttons();
    fonts();
    aligned();
    question();
    for (int i = 0; i < 2; i++) free(g_px[i]);
    return uitest_end();
}
