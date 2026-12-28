// uitest-app: userland/apps/demos/hello
//
// WHAT uapp DOES FOR AN APP THAT SAYS NOTHING, on the smallest app there
// is: Hello names a title and an on_draw that writes one line.
//
// Each default hides a mistake that used to be silent -- no size, no
// window and no word why; nothing painted, a black window; a label nobody
// initialised, jagged text on black. What a broken version would still
// pass, and what stops it: "a window opened" passes on a black one, so its
// ground is read; "the ground is right" passes with no text, so ink is
// looked for where the line is and nowhere else; a clear that ignored
// UAPP_OPAQUE passes all of that, so a surface of another colour is
// painted by an app that has the flag and must keep its colour.
#include <stdlib.h>
#include <string.h>

#include "uitest_app.h"
#include "ui/uapp.h"
#include "ui/uapp_internal.h"
#include "ui/uui_label.h"
#include "ui/utheme.h"

#define MARK 0x00FF00FFu

static int dark(uint32_t p) { return ugfx_luminance(p & 0xFFFFFF) < 128; }

// --- the window Hello gets ---------------------------------------------------

static void hello(void) {
    utest_check(uitest_app_start(1, (char *[]){ "hello", NULL }), "an app with no size opens a window");
    int w = uitest_app_w(), h = uitest_app_h();
    utest_check(w == UAPP_DEFAULT_COLS * ugfx_char_advance('n'), "...as wide as the default's columns, in the session's font");
    utest_check(h == UAPP_DEFAULT_ROWS * ugfx_char_h(), "...and as tall as its lines");
    utest_check(!strcmp(uitest_app_title(), "Hello"), "...with its title");

    int tw = ugfx_text_width("Hello, SaunaOS!"), in = 0, out = 0, ground = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t p = uitest_app_pixel(x, y) & 0xFFFFFF;
            int box = x >= 20 && x < 20 + tw && y >= 20 && y < 20 + ugfx_glyph_h();
            if (box) in += dark(p);
            else if (p == (UTHEME_PANEL_BG & 0xFFFFFF)) ground++;
            else out++;
        }
    utest_check(in > 40, "uapp_text() draws the line in the theme's ink");
    utest_check(ground > 0 && out == 0, "everything else is the theme's ground, which the app never painted");
    utest_check(uitest_app_close() == 0, "it closes with status 0");
}

// --- who paints the ground -----------------------------------------------------

static void draw_nothing(struct uapp *a, struct uapp_draw *d) { (void)a; (void)d; }

// What top_paint() leaves at a surface's corner that was MARK all over.
static uint32_t corner(unsigned flags, void (*draw)(struct uapp *, struct uapp_draw *)) {
    enum { W = 40, H = 30 };
    static uint32_t px[W * H];
    for (int i = 0; i < W * H; i++) px[i] = MARK;
    struct ugfx_surface s = ugfx_surface_for_pixels(px, W, H);
    struct uapp_desc desc = { .flags = flags, .on_draw = draw };
    static struct uapp a;
    memset(&a, 0, sizeof a);
    a.desc = &desc;
    top_paint(&a.top, &s, 0, &a, 0, UTHEME_PANEL_BG);
    return px[W * H - 1] & 0xFFFFFF;
}

static void grounds(void) {
    uint32_t bg = UTHEME_PANEL_BG & 0xFFFFFF;
    utest_check(corner(0, 0) == bg, "a window with no on_draw is the theme's ground");
    utest_check(corner(0, draw_nothing) == bg, "...so is one whose on_draw leaves pixels alone");
    utest_check(corner(UAPP_OPAQUE, draw_nothing) == MARK, "UAPP_OPAQUE: the app paints it all, nothing is cleared first");
    utest_check(corner(UAPP_SCANOUT, draw_nothing) == MARK, "...and a UAPP_SCANOUT app stores every pixel already");
}

// --- a label nobody initialised --------------------------------------------------

static void paint_label(struct uui_label *l, uint32_t *px, int w, int h) {
    struct ugfx_surface s = ugfx_surface_for_pixels(px, w, h);
    ugfx_fill(&s, UTHEME_PANEL_BG);
    l->x = l->y = 4;
    l->w = w - 8;
    l->h = ugfx_char_h();
    uui_label_draw(&s, l);
}

static void labels(void) {
    int w = 200, h = 40;
    uint32_t *a = malloc((size_t)(w * h) * 4), *b = malloc((size_t)(w * h) * 4);
    struct uui_label zeroed = { .text = "Hello, SaunaOS!" }, made;
    uui_label_init(&made, "Hello, SaunaOS!");
    paint_label(&zeroed, a, w, h);
    paint_label(&made, b, w, h);
    utest_check(!memcmp(a, b, (size_t)(w * h) * 4), "a zeroed label draws exactly as an initialised one");

    // Black ink ON A GROUND is a colour somebody chose: its edges blend into that ground.
    struct uui_label black = { .text = "Hello, SaunaOS!", .fg = 0x000000, .bg = 0xFFFF00 };
    paint_label(&black, a, w, h);
    int blended = 0;
    for (int i = 0; i < w * h; i++) blended += (a[i] & 0xFF) == 0 && (a[i] & 0xFFFF00) != 0;
    utest_check(blended > 10, "a label given one of the two keeps both");
    free(a);
    free(b);
}

// --- why a window did not open -----------------------------------------------------

static void refusals(void) {
    static struct uapp a;
    struct uapp_window_desc d = { .title = "Sizeless" };
    char line[160];
    size_t m = uitest_log_mark();
    utest_check(!uapp_window_open(&a, &d), "a second window still needs a size");
    utest_check(uitest_log_find(m, "uapp: no window for \"Sizeless\": ", line, sizeof line) && strstr(line, "size"),
                "...and the log says that is why");
}

int main(void) {
    uitest_begin("hello_app", "uapp's defaults: a size, a ground, the theme's colours, a reason");
    // The app FIRST: a refusal looks for a desktop, and the answer is kept.
    hello();
    grounds();
    labels();
    refusals();
    return uitest_end();
}
