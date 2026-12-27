// pic16.c -- which of a program's screens is its picture (pic16.h).
#include "pic16.h"

#include <stdlib.h>
#include <string.h>

#define TITLE_LOOKS 60                       // the first minute of graphics
#define TITLE_LIT 350                        // thousandths: a logo on black is under it
#define TITLE_SCORE 500                      // Quake's console scores 274, Heretic's dark title 783
#define SCENE_LIT 20                         // all but black: no picture at all
#define WINDOW_LOOKS 5
#define N (PIC16_TW * PIC16_TH)

void pic16_shrink(const uint32_t *px, int w, int h, int tw, int th, uint32_t *out) {
    for (int y = 0; y < th; y++) {
        int y0 = y * h / th, y1 = (y + 1) * h / th;
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < tw; x++) {
            int x0 = x * w / tw, x1 = (x + 1) * w / tw;
            if (x1 <= x0) x1 = x0 + 1;
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int yy = y0; yy < y1 && yy < h; yy++)
                for (int xx = x0; xx < x1 && xx < w; xx++, n++) {
                    uint32_t p = px[yy * w + xx];
                    r += p >> 16 & 0xFF;
                    g += p >> 8 & 0xFF;
                    b += p & 0xFF;
                }
            out[y * tw + x] = n ? (r / n) << 16 | (g / n) << 8 | b / n : 0;
        }
    }
}

static int most(uint32_t p) {
    int r = p >> 16 & 0xFF, g = p >> 8 & 0xFF, b = p & 0xFF, m = r > g ? r : g;
    return m > b ? m : b;
}
static int least(uint32_t p) {
    int r = p >> 16 & 0xFF, g = p >> 8 & 0xFF, b = p & 0xFF, m = r < g ? r : g;
    return m < b ? m : b;
}

unsigned pic16_score(const uint32_t *t, unsigned *lit_out) {
    unsigned lit = 0, edge = 0, colour = 0;
    for (int i = 0; i < N; i++) {
        lit += most(t[i]) > 40;
        colour += most(t[i]) - least(t[i]) > 60;
        if ((i + 1) % PIC16_TW) edge += abs(most(t[i]) - most(t[i + 1])) > 24;
    }
    lit = lit * 1000 / N;
    edge = edge * 1000 / N;
    if (lit_out) *lit_out = lit;
    return lit / 2 + colour * 1000 / N + (edge < 400 ? edge : 400);
}

// The same picture but for a blinking word or a moving star: under six in a hundred differ.
static int same(const uint32_t *a, const uint32_t *b) {
    int n = 0;
    for (int i = 0; i < N; i++) {
        int r = abs((int)(a[i] >> 16 & 0xFF) - (int)(b[i] >> 16 & 0xFF)), g = abs((int)(a[i] >> 8 & 0xFF) - (int)(b[i] >> 8 & 0xFF)),
            l = abs((int)(a[i] & 0xFF) - (int)(b[i] & 0xFF));
        n += (r * 299 + g * 587 + l * 114) / 1000 > 8;
    }
    return n * 100 < N * 6;
}

static void drop(struct pic16_shot *s) {
    free(s->px);
    memset(s, 0, sizeof *s);
}

int pic16_keep(struct pic16_shot *s, const uint32_t *px, int w, int h) {
    int tw = w, th = h;
    if (w <= 0 || h <= 0) return -1;
    if (tw > PIC16_MAX_W) { th = (int)((int64_t)th * PIC16_MAX_W / tw); tw = PIC16_MAX_W; }
    if (th > PIC16_MAX_H) { tw = (int)((int64_t)tw * PIC16_MAX_H / th); th = PIC16_MAX_H; }
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    if (!s->px || s->w != tw || s->h != th) {
        drop(s);
        if (!(s->px = malloc(sizeof *s->px * (size_t)tw * (size_t)th))) return -1;
        s->w = tw;
        s->h = th;
    }
    if (tw == w && th == h) memcpy(s->px, px, sizeof *px * (size_t)w * (size_t)h);
    else pic16_shrink(px, w, h, tw, th, s->px);
    return 0;
}

void pic16_free(struct pic16 *p) {
    drop(&p->title);
    drop(&p->now);
    drop(&p->before);
}

void pic16_init(struct pic16 *p, int want_title) {
    pic16_free(p);
    memset(p, 0, sizeof *p);
    p->want_title = (uint8_t)(want_title != 0);
}

void pic16_look(struct pic16 *p, const uint32_t *px, int w, int h, int text) {
    if (text && p->gfx) { p->still = 0; return; }   // back in text, a game is starting or leaving
    if (!text && !p->gfx) {                          // its first graphics: an extender's banner is not its picture
        drop(&p->now);
        drop(&p->before);
        p->gfx = 1;
        p->looks = p->still = p->in_window = 0;
        p->have_thumb = 0;
    }
    uint32_t *t = p->t;
    unsigned lit;
    pic16_shrink(px, w, h, PIC16_TW, PIC16_TH, t);
    p->still = p->have_thumb && same(t, p->thumb) ? p->still + 1 : 0;
    memcpy(p->thumb, t, sizeof p->thumb);
    p->have_thumb = 1;
    unsigned score = pic16_score(t, &lit);
    p->looks++;
    if (!text && p->want_title && p->looks <= TITLE_LOOKS && p->still >= 2 && lit > TITLE_LIT && score >= TITLE_SCORE &&
        (!p->title.px || score * 10 > p->title.score * 13) && pic16_keep(&p->title, px, w, h) == 0)
        p->title.score = score;
    if (p->in_window == WINDOW_LOOKS) {
        struct pic16_shot was = p->before;
        if (p->now.score) { p->before = p->now; p->now = was; }   // the old one's memory for the next
        p->now.score = 0;
        p->in_window = 0;
    }
    if (lit > SCENE_LIT && score > p->now.score && pic16_keep(&p->now, px, w, h) == 0)
        p->now.score = score;
    p->in_window++;
}

const struct pic16_shot *pic16_pick(const struct pic16 *p, int *title) {
    *title = p->title.px != 0;
    if (p->title.px) return &p->title;
    if (p->before.px) return &p->before;
    return p->now.px && p->now.score ? &p->now : 0;
}
