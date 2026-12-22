// The Calculator's display; see calc_display.h.
#include "apps/apps/calculator/calc_display.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_primitives.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FACE_PATH "/usr/share/fonts/liberation-sans.ttf"

// THE LARGE FACES, regular weight, which ugfx_font_display() is not: two for
// the display and the keys' own. Each is a whole face rasterized, so the
// middle one waits until a line needs it.
enum { FACE_LARGE, FACE_MIDDLE, FACE_KEY, FACES };
static struct face { struct ugfx_font f; void *arena; int px, ok; } g_face[FACES];

static char *g_sum, *g_text;   // the two lines, or NULL (memory out)
static int g_error;            // g_text is a sentence, not a number
static const char *g_note;

// From the SESSION's height: asked while one of these is selected,
// ugfx_char_h() would scale the scale.
static int line_h(void) { return ugfx_font_session(UGFX_FONT_REGULAR)->line_h; }

static const struct ugfx_font *face(int which) {
    struct face *f = &g_face[which];
    int lh = line_h(), px = which == FACE_LARGE ? lh * 2 : which == FACE_MIDDLE ? lh * 4 / 3 : lh;
    if (px != f->px) {
        free(f->arena);
        f->px = px;
        unsigned long need = ugfx_font_arena_size(px);
        f->arena = malloc(need);
        f->ok = f->arena && ugfx_font_load(FACE_PATH, px, 0, &f->f, f->arena, need);
    }
    return f->ok ? &f->f : ugfx_font_session(UGFX_FONT_REGULAR);
}

const struct ugfx_font *calc_key_font(void) { return face(FACE_KEY); }

void calc_display_measure(struct uui_custom *w) {
    w->w = 34 * ugfx_char_advance('n');   // the least: the keys under it are wider
    w->h = line_h() * 7 / 2 + ugfx_px(24);
}

// What is being typed: `text`, taken.
static void show_typing(char *text) {
    free(g_sum);
    free(g_text);
    g_sum = NULL;
    g_text = text;
    g_error = 0;
}

// `sum`, taken, over its answer or the reason there is none.
static void show_answer(char *sum, enum uexpr_result result, const char *value) {
    show_typing(strdup(result == UEXPR_OK ? value : calc_why(result)));
    g_error = result != UEXPR_OK;
    if (sum && asprintf(&g_sum, "%s =", sum) < 0) g_sum = NULL;
    free(sum);
}

void calc_display_update(const struct calc *c) {
    char v[CALC_SHOW_MAX];
    calc_show_value(c->value, v);
    if (c->done) show_answer(calc_show(c->expr, &c->ans, 0), c->result, v);
    else show_typing(calc_show(c->len ? c->expr : "0", &c->ans, 1));
}

void calc_display_update_prog(const struct calc_prog *p) {
    char v[PROG_SHOW_MAX];
    calc_prog_show_value(p->value, p->mode, v);
    if (p->done) show_answer(calc_prog_show(p, 0), p->result, v);
    else show_typing(p->len ? calc_prog_show(p, 1) : strdup("0"));
}

void calc_display_note(const char *note) { g_note = note; }

const char *calc_display_sum(void)  { return g_sum ? g_sum : ""; }
const char *calc_display_text(void) { return g_text ? g_text : ""; }

// The longest END of `t` that fits beside an ellipsis: what is being typed is
// at the end.
static void draw_tail(struct ugfx_surface *s, int x, int y, int room, const char *t, uint32_t ink) {
    static const char dots[] = "\xE2\x80\xA6";
    int at = 0, dw = ugfx_text_width(dots);
    while (t[at] && ugfx_text_width(t + at) + dw > room) {
        uint32_t cp;
        int next = ugfx_text_decode(t, at, -1, &cp);
        if (next == at) break;
        at = next;
    }
    int w = ugfx_text_width(t + at);
    ugfx_draw_string(s, x + room - w - dw, y, dots, ink, UGFX_TRANSPARENT);
    ugfx_draw_string(s, x + room - w, y, t + at, ink, UGFX_TRANSPARENT);
}

void calc_display_draw(struct ugfx_surface *s, const struct uui_custom *c) {
    const struct utheme *t = utheme_current();
    uui_control_frame(s, c->x, c->y, c->w, c->h, UTHEME_WHITE, t->separator);
    int px = ugfx_px(12), x = c->x + px, room = c->w - 2 * px;
    if (room <= 0) return;

    const char *sum = calc_display_sum(), *text = calc_display_text();
    int sw = ugfx_text_width(sum), sy = c->y + ugfx_px(8), nw = 0;
    if (g_note) {
        ugfx_draw_string_elided(s, x, sy, room, g_note, t->text_muted, UGFX_TRANSPARENT);
        nw = ugfx_text_width(g_note) + px;
    }
    if (sw <= room - nw) ugfx_draw_string(s, x + room - sw, sy, sum, t->text_muted, UGFX_TRANSPARENT);
    else if (room > nw) ugfx_draw_string_elided(s, x + nw, sy, room - nw, sum, t->text_muted, UGFX_TRANSPARENT);

    uint32_t ink = g_error ? utheme_severity(UTHEME_SEV_ERROR) : t->text;
    const struct ugfx_font *was = ugfx_font_current();
    int fits = 0;
    for (int i = 0; i <= FACE_MIDDLE && !g_error && !fits; i++) {
        ugfx_set_font(face(i));
        fits = ugfx_text_width(text) <= room;
    }
    if (!fits) ugfx_set_font(was);
    // Centred in what is under the sum's line, whichever size it is in.
    int top = sy + line_h(), h = ugfx_char_h();
    int y = top + (c->y + c->h - ugfx_px(6) - top - h) / 2;
    int w = ugfx_text_width(text);
    if (w <= room) ugfx_draw_string(s, x + room - w, y, text, ink, UGFX_TRANSPARENT);
    else if (g_error) ugfx_draw_string_elided(s, x, y, room, text, ink, UGFX_TRANSPARENT);
    else draw_tail(s, x, y, room, text, ink);
    ugfx_set_font(was);
}
