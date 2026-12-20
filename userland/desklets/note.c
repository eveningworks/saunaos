// The Note desklet: a few lines typed onto the desktop, kept in its own
// folder (ui/udesklet.h; its manifest is data/usr/share/desklets/note.desklet).
//
// THE TEXT IS A uui_textview -- the toolkit's scrolling text, its bar,
// thumb, trough and wheel -- drawn as a MASK: a view fills its box, and a
// desklet must not hide the look's ground, so it is drawn white on black
// into a surface of its own and its ink laid over the ground by that
// coverage; the selection and the bar come out as fainter ink.
#include "ui/udesklet.h"
#include "ui/ugfx.h"
#include "ui/utext.h"
#include "ui/uui_edit.h"
#include "ui/uui_textview.h"
#include "ui/uui_primitives.h"   // the slim thumb
#include "rt/sys.h"
#include "win_proto.h"   // WIN_CURSOR_*
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SAVE_AFTER_MS 1000   // typing pauses this long before the file is written
#define BLINK_MS      500

struct note {
    struct uui_textview tv;
    char buf[UTEXT_CAP];
    struct ugfx_surface mask;
    int dirty, caret, on_bar, bar_hot;
    uint64_t typed_at;   // ms
};

static uint64_t now_ms(void) { return sys_monotonic_ns() / 1000000ull; }
static void thin_bar(struct note *n, int w, int h);

// A tick only while there is something to do at one: a caret to blink, or
// typed text not yet in its file.
static void pace(struct udesklet *d) {
    const struct note *n = d->state;
    d->host->set_tick(d, d->focused || n->dirty ? BLINK_MS : 0);
}

// UTEXT PLACES EVERY GLYPH ON A MONOSPACE GRID (utext.c's top), so the
// mono face is selected around every call that measures outside the view
// -- the view selects it itself for its own drawing.
static int index_at(struct note *n, int x, int y) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_mono(0));
    int i = utext_index_at_point(&n->tv.tb, 0, 0, uui_textview_text_w(&n->tv), n->tv.h, x, y);
    ugfx_set_font(was);
    return i;
}

static char *file_path(struct udesklet *d) {
    const char *dir = d->host->data_dir(d);
    if (!dir) return 0;
    size_t n = strlen(dir) + 16;
    char *p = malloc(n);
    if (p) snprintf(p, n, "%s/note.txt", dir);
    return p;
}

static void save(struct udesklet *d) {
    struct note *n = d->state;
    char *p = file_path(d);
    if (!p) return;
    FILE *f = fopen(p, "w");
    if (f) {
        fwrite(n->buf, 1, (size_t)n->tv.tb.count, f);
        if (fclose(f) == 0) n->dirty = 0;
    }
    free(p);
}

static void load(struct udesklet *d) {
    struct note *n = d->state;
    char *p = file_path(d);
    FILE *f = p ? fopen(p, "r") : 0;
    free(p);
    if (!f) return;
    char chunk[512];
    size_t got;
    while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) utext_insert_text(&n->tv.tb, chunk, (int)got);
    fclose(f);
    uui_edit_place(&n->tv.tb.ed, utext_edit_ops(), &n->tv.tb, 0, 0);   // opened at the top
    utext_scroll_top(&n->tv.tb);
}

// THE BAR CAN BE HIDDEN (its setting): the wheel and the keys still scroll.
static void read_settings(struct udesklet *d) {
    struct note *n = d->state;
    n->tv.policy = d->host->setting_on(d, "scrollbar") ? UUI_TEXTVIEW_AUTO : UUI_TEXTVIEW_NEVER;
}

static void setting_changed(struct udesklet *d, const char *key) {
    (void)key;
    read_settings(d);
    d->host->redraw(d);
}

static int create(struct udesklet *d) {
    struct note *n = calloc(1, sizeof *n);
    if (!n) return 0;
    d->state = n;
    uui_textview_init(&n->tv, 0, 0, d->w, d->h, ugfx_rgb(255, 255, 255), 0, ugfx_rgb(72, 72, 72),
                      n->buf, UTEXT_CAP);
    n->tv.editable = 1;
    read_settings(d);
    load(d);
    pace(d);
    return 1;
}

static void destroy(struct udesklet *d) {
    struct note *n = d->state;
    if (n->dirty) save(d);
    free(n->mask.pixels);
    free(n);
}

static void draw(struct udesklet *d, struct ugfx_surface *s) {
    struct note *n = d->state;
    int w = d->w, h = d->h;
    if (!n->mask.pixels || n->mask.w != w || n->mask.h != h) {
        free(n->mask.pixels);
        uint32_t *px = malloc((size_t)w * (size_t)h * 4);
        if (!px) { n->mask.pixels = 0; return; }
        n->mask = ugfx_surface_for_pixels(px, w, h);
    }
    if (!n->tv.tb.count && !d->focused) {
        ugfx_draw_string_elided(s, 0, 0, w, "Click to write a note", d->ink_muted, UGFX_TRANSPARENT);
        return;
    }
    uui_textview_set_geometry(&n->tv, 0, 0, w, h);
    n->tv.show_caret = d->focused && n->caret;
    uui_textview_draw(&n->mask, &n->tv);
    thin_bar(n, w, h);
    uint32_t ink = d->ink;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            uint8_t a = (uint8_t)((n->mask.pixels[(size_t)j * w + i] >> 8) & 0xFF);
            if (a) ugfx_blend_pixel(s, i, j, ink, a);
        }
}

// A SLIM BAR over the view's own: the toolkit's strip stays where a press
// grabs and pages (a wider target than it looks, an overlay bar's), but a
// note on the desktop shows only a thin thumb -- wider under the pointer.
static void thin_bar(struct note *n, int w, int h) {
    if (!uui_textview_scrollbar_visible(&n->tv)) return;
    int tw = uui_textview_text_w(&n->tv);
    ugfx_fill_rect(&n->mask, tw, 0, w - tw, h, 0);
    int total, vis, tp, vp, op;
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_mono(0));
    utext_metrics(&n->tv.tb, tw, h, &total, &vis);
    utext_bar_units(&n->tv.tb, total, vis, &tp, &vp, &op);
    ugfx_set_font(was);
    if (tp <= vp) return;
    int hot = n->bar_hot || n->on_bar;
    int bw = ugfx_px(hot ? 6 : 4), th = h * vp / tp;
    if (th < ugfx_px(16)) th = ugfx_px(16);
    int top = tp - vp - op;   // utext counts its offset from the bottom
    int ty = top * (h - th) / (tp - vp);
    uint8_t ink = hot ? 210 : 140;
    uui_fill_round_rect(&n->mask, w - bw - ugfx_px(1), ty, bw, th, bw / 2, ugfx_rgb(ink, ink, ink));
}

static void edited(struct udesklet *d) {
    struct note *n = d->state;
    n->dirty = 1;
    n->typed_at = now_ms();
    n->caret = 1;   // a caret that moved is shown at once
    pace(d);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_mono(0));
    utext_reveal_cursor(&n->tv.tb, uui_textview_text_w(&n->tv), n->tv.h);
    ugfx_set_font(was);
}

static int key(struct udesklet *d, int k, unsigned mods) {
    struct note *n = d->state;
    struct utext *t = &n->tv.tb;
    int used = k == '\n' || k == '\r' ? (utext_insert(t, '\n'), 1) : utext_key(t, k, mods);
    if (used) edited(d);
    return used;
}

static void press(struct udesklet *d, int x, int y, unsigned buttons) {
    (void)buttons;
    struct note *n = d->state;
    uui_textview_set_geometry(&n->tv, 0, 0, d->w, d->h);
    // THE BAR FIRST: its thumb grabs, its trough pages (uui_textview.h).
    n->on_bar = uui_textview_drag_start(&n->tv, x, y);
    if (!n->on_bar) {
        uui_edit_place(&n->tv.tb.ed, utext_edit_ops(), &n->tv.tb, index_at(n, x, y), 0);
        n->caret = 1;
    }
    d->host->redraw(d);
}

static void motion(struct udesklet *d, int x, int y, unsigned buttons) {
    struct note *n = d->state;
    if (!(buttons & 1)) {
        // THE BAR'S HOVER: slim at rest, wider under the pointer.
        int hot = x >= 0 && uui_textview_scrollbar_visible(&n->tv) && x >= uui_textview_text_w(&n->tv);
        if (hot != n->bar_hot) { n->bar_hot = hot; d->host->redraw(d); }
        return;
    }
    if (n->on_bar) uui_textview_drag(&n->tv, x, y);
    else uui_edit_place(&n->tv.tb.ed, utext_edit_ops(), &n->tv.tb, index_at(n, x, y), 1);
    d->host->redraw(d);
}

static void release(struct udesklet *d, int x, int y, unsigned buttons) {
    (void)x; (void)y; (void)buttons;
    struct note *n = d->state;
    uui_textview_drag_end(&n->tv);
    n->on_bar = 0;
}

static void wheel(struct udesklet *d, int notches) {
    struct note *n = d->state;
    uui_textview_wheel(&n->tv, notches);
}

// THE I-BEAM over the text, the arrow over the bar.
static int cursor_at(struct udesklet *d, int x, int y) {
    struct note *n = d->state;
    (void)y;
    return x < uui_textview_text_w(&n->tv) ? WIN_CURSOR_TEXT : WIN_CURSOR_DEFAULT;
}

static void tick(struct udesklet *d) {
    struct note *n = d->state;
    if (n->dirty && now_ms() - n->typed_at >= SAVE_AFTER_MS) { save(d); pace(d); }
    if (!d->focused) return;
    n->caret = !n->caret;
    d->host->redraw(d);
}

static void focus(struct udesklet *d, int focused) {
    struct note *n = d->state;
    n->caret = focused;
    if (!focused && n->dirty) save(d);
    pace(d);
}

const struct udesklet_plugin desklet_plugin = {
    .abi = UDESKLET_ABI,
    .create = create,
    .destroy = destroy,
    .draw = draw,
    .tick = tick,
    .press = press,
    .motion = motion,
    .release = release,
    .key = key,
    .focus = focus,
    .setting_changed = setting_changed,
    .cursor_at = cursor_at,
    .wheel = wheel,
};
