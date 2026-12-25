// The title bar's buttons (ui/uui_caption.h) in every style and at three bar heights, as PIXELS: the
// three fit the bar in order without touching the next; each glyph is centred in its button; a quiet
// button at rest is bare bar, and under the pointer a face with the Controls corner; close turns the
// theme's red only when hot; Breeze's keeps a disc on close alone; and each `desktop.titlebar` word gives
// a bar whose title reads on it.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <string.h>
#include "uitest.h"
#include "ui/utheme.h"
#include "ui/uui_caption.h"

#define SW 300
#define SH 64
static uint32_t g_px[SW * SH];
static struct ugfx_surface g_s = { .pixels = g_px, .w = SW, .h = SH };
static const char *const STYLE[UTHEME_CAPTION_COUNT] = { "discs", "rectangles", "quiet", "arrows", "parts" };

static uint32_t at(int x, int y) { return g_px[y * SW + x]; }

// Draws one button on a bare bar; the box of what it changed. 0 when nothing did.
static int ink_box(const struct utheme *t, const struct uui_caption *c, int kind, enum uui_state st, int box[4]) {
    for (int i = 0; i < SW * SH; i++) g_px[i] = t->titlebar;
    int x = uui_caption_x(c, SW, kind == UUI_CAPTION_RESTORE ? UUI_CAPTION_MAX : kind);
    uui_caption_draw(&g_s, t, c, kind, x, 4 + c->y, t->titlebar, t->titlebar_text, st, 0);
    box[0] = SW; box[1] = SH; box[2] = box[3] = -1;
    for (int y = 0; y < SH; y++)
        for (int px = 0; px < SW; px++) {
            if (at(px, y) == t->titlebar) continue;
            if (px < box[0]) box[0] = px;
            if (px > box[2]) box[2] = px;
            if (y < box[1]) box[1] = y;
            if (y > box[3]) box[3] = y;
        }
    return box[2] >= 0;
}

static int lum(uint32_t c) { return ugfx_luminance(c); }

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("caption", "a title bar's buttons, every style");
    struct utheme t;
    char name[96], d[96];
    int box[4];
    static const int BARS[] = { 8, 11, 24, 32, 48 };   // the first two: a theme card's
    for (int s = 0; s < UTHEME_CAPTION_COUNT; s++) {
        int fit = 1, centred = 1;
        d[0] = 0;
        for (unsigned b = 0; b < sizeof BARS / sizeof BARS[0]; b++) {
            struct uui_caption c;
            utheme_default(&t);
            t.caption_style = (uint8_t)s;
            uui_caption_layout(s, BARS[b], &c);
            int mn = uui_caption_x(&c, SW, UUI_CAPTION_MIN), mx = uui_caption_x(&c, SW, UUI_CAPTION_MAX);
            int cl = uui_caption_x(&c, SW, UUI_CAPTION_CLOSE);
            fit &= mn + c.w <= mx && mx + c.w <= cl && cl + c.w <= SW && c.y >= 0 && c.y + c.h <= BARS[b];
            for (int k = UUI_CAPTION_MIN; k <= UUI_CAPTION_RESTORE; k++) {
                if (!ink_box(&t, &c, k, UUI_STATE_REST, box)) { centred = 0; continue; }
                int x = uui_caption_x(&c, SW, k == UUI_CAPTION_RESTORE ? UUI_CAPTION_MAX : k);
                fit &= box[2] - box[0] + 1 <= c.w + (c.gap ? c.gap - 1 : -1);   // clear of the next one's
                int off = box[0] + box[2] - (2 * x + c.w - 1);
                if (off < -2 || off > 2) {
                    centred = 0;
                    snprintf(d, sizeof d, "kind %d on a %d px bar is %d half-pixels off", k, BARS[b], off);
                }
            }
        }
        snprintf(name, sizeof name, "%s: three buttons in order, none on the next, from 8 to 48 px", STYLE[s]);
        utest_check(fit, name);
        snprintf(name, sizeof name, "%s: every glyph drawn, centred across its button", STYLE[s]);
        utest_check_detail(centred, name, d);
    }

    // Quiet, the default: bare at rest, a rounded face under the pointer.
    utheme_default(&t);
    struct uui_caption c;
    utest_check(t.caption_style == UTHEME_CAPTION_QUIET, "the default theme's buttons are the quiet ones");
    uui_caption_layout(t.caption_style, 32, &c);
    ink_box(&t, &c, UUI_CAPTION_MIN, UUI_STATE_REST, box);
    utest_check_detail(box[2] - box[0] + 1 < c.w / 2 && box[3] - box[1] + 1 <= 2, "quiet: at rest only the dash is drawn", "");
    int x = uui_caption_x(&c, SW, UUI_CAPTION_MIN), y = 4 + c.y;
    ink_box(&t, &c, UUI_CAPTION_MIN, UUI_STATE_HOVER, box);
    utest_check(box[0] == x && box[2] == x + c.w - 1 && at(x, y) == t.titlebar && at(x + c.w / 2, y) != t.titlebar,
                "...under the pointer the whole button lights, its corners cut");
    int cx = uui_caption_x(&c, SW, UUI_CAPTION_CLOSE);
    ink_box(&t, &c, UUI_CAPTION_CLOSE, UUI_STATE_REST, box);
    uint32_t rest = at(cx + 4, y + 4);
    ink_box(&t, &c, UUI_CAPTION_CLOSE, UUI_STATE_HOVER, box);
    utest_check(rest == t.titlebar && at(cx + 4, y + 4) == t.danger_bg, "...and close is red under the pointer only");

    t.caption_style = UTHEME_CAPTION_ROUND;
    uui_caption_layout(t.caption_style, 32, &c);
    y = 4 + c.y;
    ink_box(&t, &c, UUI_CAPTION_CLOSE, UUI_STATE_REST, box);
    int close_w = box[2] - box[0] + 1;
    ink_box(&t, &c, UUI_CAPTION_MAX, UUI_STATE_REST, box);
    utest_check(close_w == c.w && box[2] - box[0] + 1 < c.w, "arrows: a disc behind close at rest, none behind maximize");

    static const char *const WORDS[] = { "blue", "light", "grey", "dark", "classic" };
    for (int i = 0; i < 5; i++) {
        utheme_default(&t);
        t.titlebar = 0x123456;
        int ok = utheme_titlebar(&t, WORDS[i]);
        int on = lum(t.titlebar) - lum(t.titlebar_text), behind = lum(t.titlebar_inactive) - lum(t.titlebar_inactive_text);
        snprintf(name, sizeof name, "desktop.titlebar=%s: its own bar, the title readable in use and behind", WORDS[i]);
        snprintf(d, sizeof d, "luminance apart by %d and %d", on, behind);
        utest_check_detail(ok && t.titlebar != 0x123456 && (on > 110 || on < -110) && (behind > 95 || behind < -95), name, d);
    }
    struct utheme was;
    utheme_default(&t);
    was = t;
    utest_check(!utheme_titlebar(&t, "theme") && !utheme_titlebar(&t, "nonsense") && !memcmp(&was, &t, sizeof t),
                "\"theme\" and an unknown word leave the theme's own bar");
    return utest_end();
}
