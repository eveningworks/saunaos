// page.c -- a program's page (page.h).
//
// ONE WALK PLACES AND DRAWS: walk() goes down the page; with no surface it only places the controls and the
// clickable words, with one it paints them. What is hit is so always what is seen, and the height the scroll
// view asks for is where the walk ends -- for the width rpage_measure() was told, never the page's own.
#include <string.h>
#include "base/ulog.h"
#include "media/icon_cache.h"
#include "ui/uui_button.h"
#include "ui/uui_label.h"
#include "ui/uui_para.h"
#include "ui/uui_primitives.h"
#include "ui/uui_route.h"
#include "ui/uui_sbar.h"
#include "ui/utextflow.h"
#include "ui/utheme.h"
#include "apps/apps/retrolauncher/page.h"
#include "apps/apps/retrolauncher/pics.h"
#include "win_proto.h"

#define INK 0xFFFFFFu                        // on the band, whatever the theme
#define COL_MIN 300                          // a settings card no narrower than this beside another

void rpage_init(struct rpage *p) {
    memset(p, 0, sizeof *p);
    p->hover = p->armed = -1;
}

static int margin(void) { return ugfx_px(28); }
static int row_h(void) { return utheme_control_h() + ugfx_px(10); }
static uint32_t line(void) { return ugfx_blend(UTHEME_CARD, UTHEME_SEPARATOR, 130); }   // between a card's rows
static uint32_t dim(void) { return uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED); }

static void bold(struct ugfx_surface *s, int x, int y, int w, const char *t, uint32_t fg, uint32_t bg) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    ugfx_draw_string_elided(s, x, y, w, t, fg, bg);
    ugfx_set_font(was);
}

// A clickable place; its index, to ask whether the pointer is on it.
static int add_hot(struct rpage *p, int x, int y, int w, int h, int act) {
    if (!act || p->nhot == RPAGE_HOT) return -1;
    p->hot[p->nhot].x = x; p->hot[p->nhot].y = y; p->hot[p->nhot].w = w; p->hot[p->nhot].h = h;
    p->hot[p->nhot].act = act;
    return p->nhot++;
}

static void place(struct uui_item *it, int x, int y, int w, int h) {
    it->hidden = 0;
    if (it->ops->set_geometry) it->ops->set_geometry(it->widget, x, y, w, h);
}

// A word to click: the accent, underlined under the pointer. Its width.
static int link_word(struct rpage *p, struct ugfx_surface *s, int x, int y, const char *t, int act, uint32_t bg) {
    int w = ugfx_text_width(t), lh = ugfx_char_h(), pad = ugfx_px(4);
    int k = add_hot(p, x - pad, y - pad, w + 2 * pad, lh + 2 * pad, act);
    if (s) {
        ugfx_draw_string(s, x, y, t, UTHEME_ACCENT, bg);
        if (k >= 0 && k == p->hover) ugfx_fill_rect(s, x, y + lh - 1, w, 1, UTHEME_ACCENT);
    }
    return w;
}

// A picture's ground: a pale rounded tile, a little darker towards its foot, on a soft shadow.
void rpage_tile(struct ugfx_surface *s, int x, int y, int w, int h, int radius, int hot) {
    uui_soft_shadow(s, x, y, w, h, radius, 3, ugfx_px(3), 16, 16);
    uint32_t top = hot ? ugfx_rgb(0xF6, 0xF9, 0xFD) : ugfx_rgb(0xEA, 0xEF, 0xF7), foot = ugfx_rgb(0xC9, 0xD3, 0xE2);
    int band = ugfx_px(4);
    struct ugfx_clip was;
    ugfx_clip_save(s, &was);
    for (int i = 0; i < h; i += band) {
        int bh = i + band > h ? h - i : band;
        uint32_t c = ugfx_blend(top, foot, (uint8_t)(i * 255 / h));
        if (i >= radius && i + bh <= h - radius) { ugfx_fill_rect(s, x, y + i, w, bh, c); continue; }
        ugfx_clip_intersect(s, x, y + i, w, bh);  // the whole tile seen through this band: its corners stay round
        uui_fill_round_rect(s, x, y, w, h, radius, c);
        ugfx_clip_restore(s, &was);
    }
}

// --- the band: the picture, the name, Run and the chips ---------------------------------------------------

// The chips from (x, y) on, wrapped at `w`; the height they take.
static int chips(struct rpage *p, struct ugfx_surface *s, int x, int y, int w) {
    int lh = ugfx_char_h(), h = lh + ugfx_px(8), gap = ugfx_px(8), pad = ugfx_px(11), cx = x, cy = y;
    if (!p->nchip) return 0;
    for (int i = 0; i < p->nchip; i++) {
        const struct rpage_chip *c = &p->chip[i];
        int dot = c->dot ? ugfx_px(8) : 0, lead = dot ? dot + ugfx_px(7) : 0;
        int cw = ugfx_text_width(c->text) + 2 * pad + lead;
        if (cw > w) cw = w;
        if (cx > x && cx + cw > x + w) { cx = x; cy += h + ugfx_px(6); }
        int k = add_hot(p, cx, cy, cw, h, c->act);
        if (s) {
            uint32_t ground = ugfx_blend(ugfx_blend(p->hero_a, p->hero_b, 90), INK, k >= 0 && k == p->hover ? 62 : 36);
            uui_fill_round_rect(s, cx, cy, cw, h, UUI_CAPSULE, ground);
            if (dot) uui_fill_round_rect(s, cx + pad, cy + (h - dot) / 2, dot, dot, UUI_CAPSULE, c->dot);
            ugfx_draw_string_elided(s, cx + pad + lead, cy + (h - lh) / 2, cw - 2 * pad - lead, c->text, INK, ground);
        }
        cx += cw + gap;
    }
    return cy + h - y;
}

// `shot` fitted to the pw x ph frame, made again only for another shot or another frame. 0: there is none.
static int shot(struct rpage *p, int pw, int ph) {
    if (!p->shot) return 0;
    if (p->fit.px && p->fit_gen == p->shot_gen && p->fit_w == pw && p->fit_h == ph) return 1;
    int in = p->shot_fill ? 0 : ugfx_px(10);     // a window stands on the tile, with room round it
    p->fit_gen = p->shot_gen;
    p->fit_w = pw;
    p->fit_h = ph;
    return rpic_fit(p->shot, p->shot_fill, pw - 2 * in, ph - 2 * in, &p->fit) == 0;
}

// Five stars, `rating` of 500 of them lit to the pixel, then the figure and who says so.
static int stars_h(void) { return ugfx_char_h() + ugfx_px(4); }
static void stars(const struct rpage *p, struct ugfx_surface *s, int x, int y, int w) {
    int d = stars_h(), step = d + ugfx_px(3), lh = ugfx_char_h(), ty = y + (d - lh) / 2;
    const struct uimg *im = icon_get("tb-star", d);
    uint32_t ground = ugfx_blend(p->hero_a, p->hero_b, 90), gold = ugfx_rgb(0xF5, 0xB9, 0x4A);
    for (int i = 0; im && i < 5; i++) {
        int lit = p->rating >= (i + 1) * 100 ? im->w : p->rating <= i * 100 ? 0 : im->w * (p->rating - i * 100) / 100;
        struct ugfx_clip was;
        ugfx_blit_tinted(s, x + i * step, y, im->w, im->h, im->px, im->w, ugfx_blend(ground, INK, 70));
        if (!lit) continue;
        ugfx_clip_save(s, &was);
        ugfx_clip_intersect(s, x + i * step, y, lit, im->h);
        ugfx_blit_tinted(s, x + i * step, y, im->w, im->h, im->px, im->w, gold);
        ugfx_clip_restore(s, &was);
    }
    int tx = x + 5 * step + ugfx_px(8), sw;
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    sw = ugfx_text_width(p->score);
    ugfx_draw_string_clipped(s, tx, ty, x + w - tx, p->score, INK, UGFX_TRANSPARENT);
    ugfx_set_font(was);
    tx += sw + ugfx_px(10);
    ugfx_draw_string_elided(s, tx, ty, x + w - tx, p->rated, ugfx_blend(p->hero_a, INK, 150), UGFX_TRANSPARENT);
}

static int band(struct rpage *p, struct ugfx_surface *s, int y, int w) {
    int m = margin(), lh = ugfx_char_h(), top = ugfx_px(22);
    int want = p->view_h * 2 / 5, lo = ugfx_px(190), hi = ugfx_px(300);
    int h = want < lo ? lo : want > hi ? hi : want;
    // 4:3, the shape of the screens these programs drew; at most two fifths of the width.
    int ph = h - 2 * top, pw = ph * 4 / 3;
    if (pw > w * 2 / 5) { pw = w * 2 / 5; ph = pw * 3 / 4; }
    int tx = p->x + m + pw + ugfx_px(26), tw = p->x + w - m - tx;
    // The name at twice the text's size, or at one and a half where that does not fit.
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_display());
    if (ugfx_text_width(p->title) > tw) ugfx_set_font(ugfx_font_title());
    const struct ugfx_font *big = ugfx_font_current();
    int th = ugfx_char_h();
    ugfx_set_font(was);
    int buttons = p->run && p->run->ops, bh = utheme_control_h() + ugfx_px(10);
    int hot = p->nhot;
    int ch = chips(p, 0, tx, 0, tw);                      // measured; placed for good below
    p->nhot = hot;
    int rh = p->rated ? ugfx_px(9) + stars_h() : 0;
    int stack = th + ugfx_px(6) + lh + rh + (buttons ? ugfx_px(20) + bh : 0) + (ch ? ugfx_px(20) + ch : 0);
    if (stack + 2 * top > h) h = stack + 2 * top;
    int ty = y + (h - stack) / 2, py = y + (h - ph) / 2;
    p->frame_x = p->x + m; p->frame_y = py; p->frame_w = pw; p->frame_h = ph;
    if (s) {
        int step = ugfx_px(4);
        for (int i = 0; i < p->w; i += step)
            ugfx_fill_rect(s, p->x + i, y, i + step > p->w ? p->w - i : step, h,
                           ugfx_blend(p->hero_a, p->hero_b, (uint8_t)(i * 255 / p->w)));
        rpage_tile(s, p->x + m, py, pw, ph, ugfx_px(6), 0);
        const struct uimg *im = p->pic;
        if (shot(p, pw, ph)) {
            const struct uimg *f = &p->fit;
            if (p->shot_fill) uui_blit_round_rect(s, p->x + m, py, pw, ph, ugfx_px(6), f->px, f->w);
            else ugfx_blit(s, p->x + m + (pw - f->w) / 2, py + (ph - f->h) / 2, f->w, f->h, f->px, f->w);
        } else if (im && im->px && im->w <= pw && im->h <= ph)
            ugfx_blit_alpha(s, p->x + m + (pw - im->w) / 2, py + (ph - im->h) / 2, im->w, im->h, im->px, im->w);
        ugfx_set_font(big);
        ugfx_draw_string_elided(s, tx, ty, tw, p->title, INK, UGFX_TRANSPARENT);
        ugfx_set_font(was);
        ugfx_draw_string_elided(s, tx, ty + th + ugfx_px(6), tw, p->meta, ugfx_blend(p->hero_a, INK, 175),
                                UGFX_TRANSPARENT);
    }
    ty += th + ugfx_px(6) + lh;
    if (s && rh) stars(p, s, tx, ty + ugfx_px(9), tw);
    ty += rh;
    if (buttons) {
        ty += ugfx_px(20);
        place(p->run, tx, ty, ugfx_px(124), bh);
        int bx = tx + ugfx_px(124) + ugfx_px(8);
        if (p->star) { place(p->star, bx, ty, bh, bh); bx += bh + ugfx_px(8); }
        if (p->gear) { place(p->gear, bx, ty, bh, bh); bx += bh + ugfx_px(8); }
        place(p->more, bx, ty, bh, bh);
        ty += bh;
    }
    if (ch) chips(p, s, tx, ty + ugfx_px(20), tw);
    return h;
}

// --- a line that needs saying: a file it lacks, why it stopped ---------------------------------------------

static int notice(struct rpage *p, struct ugfx_surface *s, const struct rpage_notice *n, int x, int y, int w) {
    int pad = ugfx_px(12), lh = ugfx_char_h(), lines = 0, right = 0;
    int plain = n->sev == UTHEME_SEV_NONE;       // something said, nothing wrong
    uint32_t hue = plain ? UTHEME_ACCENT : utheme_severity(n->sev), tint = ugfx_blend(UTHEME_CARD, hue, 34);
    const struct uimg *ico = plain ? 0 : icon_get("badge-warning", lh);
    int tx = x + pad + (ico ? ico->w + pad * 2 / 3 : 0);
    int bw = 0, bh = utheme_control_h();
    if (n->button) n->button->ops->natural_size(n->button->widget, &bw, &(int){ 0 });
    if (n->button) right = bw + pad;
    else if (n->link) right = ugfx_text_width(n->link) + pad;
    int tw = x + w - pad - right - tx;
    char ln[240];
    for (const char *t = n->text; t && *t; lines++) t = uui_label_wrap_next(t, tw, ln, sizeof ln);
    int text_h = (n->head ? lh + ugfx_px(2) : 0) + lines * (lh + ugfx_px(2));
    int h = (text_h > bh || !n->button ? text_h : bh) + 2 * ugfx_px(9);
    if (s) {
        uui_card_frame(s, x, y, w, h, ugfx_px(8), ugfx_blend(tint, hue, 90), tint);
        int ty = y + (h - text_h) / 2;
        if (ico) ugfx_blit_alpha(s, x + pad, ty, ico->w, ico->h, ico->px, ico->w);
        if (n->head) { bold(s, tx, ty, tw, n->head, UTHEME_TEXT, tint); ty += lh + ugfx_px(2); }
        for (const char *t = n->text; t && *t; ty += lh + ugfx_px(2)) {
            t = uui_label_wrap_next(t, tw, ln, sizeof ln);
            ugfx_draw_string_clipped(s, tx, ty, tw, ln, UTHEME_TEXT, tint);
        }
    }
    if (n->button) place(n->button, x + w - pad - bw, y + (h - bh) / 2, bw, bh);
    else if (n->link) link_word(p, s, x + w - right, y + (h - lh) / 2, n->link, n->act, tint);
    return h;
}

// --- what is known of the game -------------------------------------------------------------------------------------

#define ABOUT_LINES 4                        // of the paragraph, until More
int rpage_box_w(void) { return ugfx_px(132); }
int rpage_box_h(void) { return ugfx_px(168); }

// The facts from (x, y) on, a line between; their height.
static int facts(const struct rpage_about *a, struct ugfx_surface *s, int x, int y, int w) {
    int lh = ugfx_char_h(), rh = lh + ugfx_px(14), cap_w = 0;
    for (int i = 0; i < a->nfact; i++) if (ugfx_text_width(a->fact[i].cap) > cap_w) cap_w = ugfx_text_width(a->fact[i].cap);
    cap_w += ugfx_px(20);
    for (int i = 0; s && i < a->nfact; i++) {
        int ry = y + i * rh, ty = ry + (rh - lh) / 2;
        if (i) ugfx_fill_rect(s, x, ry, w, 1, line());
        ugfx_draw_string_clipped(s, x, ty, cap_w, a->fact[i].cap, dim(), UTHEME_CARD);
        ugfx_draw_string_elided(s, x + cap_w, ty, w - cap_w, a->fact[i].value, UTHEME_TEXT, UTHEME_CARD);
    }
    return a->nfact * rh;
}

static int about(struct rpage *p, struct ugfx_surface *s, int x, int y, int w) {
    struct rpage_about *a = &p->about;
    struct uui_para *t = a->text->widget;
    int pad = ugfx_px(18), gap = ugfx_px(22), lh = ugfx_char_h(), box = a->box ? rpage_box_w() + gap : 0;
    int beside = w >= ugfx_px(660), fw = beside ? w * 3 / 10 : 0;     // the facts beside the paragraph, or under it
    int tx = x + pad + box, tw = w - 2 * pad - box - (beside ? fw + gap : 0), widest;
    int lines = t->len ? utextflow_measure(t->text, t->len, tw, &widest) : 0;
    int most = a->open || lines <= ABOUT_LINES + 1 ? lines : ABOUT_LINES;   // More for one line would only move it
    int more = lines > ABOUT_LINES + 1, ly = most * lh + (more ? ugfx_px(4) + lh : 0) + (lines ? ugfx_px(12) : 0);
    int th = ly + lh, fh = facts(a, 0, 0, 0, fw), under = beside ? 0 : ugfx_px(12) + fh;
    int h = th + under;
    if (beside && fh > h) h = fh;
    if (a->box && a->box->h > h) h = a->box->h;
    h += 2 * pad;
    if (s) {
        uui_card_frame(s, x, y, w, h, ugfx_px(8), UTHEME_SEPARATOR, UTHEME_CARD);
        if (a->box) {
            const struct uimg *b = a->box;
            int bx = x + pad + (rpage_box_w() - b->w) / 2;
            uui_soft_shadow(s, bx, y + pad, b->w, b->h, ugfx_px(4), 3, ugfx_px(3), 16, 16);
            uui_blit_round_rect(s, bx, y + pad, b->w, b->h, ugfx_px(4), b->px, b->w);
        }
    }
    if (most) place(a->text, tx, y + pad, tw, most * lh);
    t->bg = UTHEME_CARD;
    if (more) link_word(p, s, tx, y + pad + most * lh + ugfx_px(4), a->open ? "Less" : "More", a->act_more, UTHEME_CARD);
    int fy = y + pad + ly, wrong = ugfx_text_width("Not this game?"), sw = ugfx_text_width(a->from);
    const char *from = a->from;
    if (sw + ugfx_px(14) + wrong > tw) sw = ugfx_text_width(from = a->from_short);
    if (s) ugfx_draw_string_elided(s, tx, fy, sw, from, dim(), UTHEME_CARD);
    link_word(p, s, tx + sw + ugfx_px(14), fy, "Not this game?", a->act_wrong, UTHEME_CARD);
    if (beside) facts(a, s, x + w - pad - fw, y + pad - ugfx_px(7), fw);
    else facts(a, s, tx, y + pad + th + ugfx_px(12), tw);
    return h;
}

// --- a card of settings -------------------------------------------------------------------------------------

// The drop-downs' width, one for every card `w` wide: what the widest asks for, while the longest
// caption keeps its room.
static int drop_width(const struct rpage *p, int w) {
    int want = ugfx_px(170), cap_w = 0, half = w * 45 / 100;
    for (int k = 0; k < RPAGE_CARDS; k++)
        for (int i = 0; i < p->card[k].n; i++) {
            const struct rpage_row *r = &p->card[k].row[i];
            int nw = 0, nh = 0, tw = ugfx_text_width(r->caption);
            if (r->control->ops->natural_size) r->control->ops->natural_size(r->control->widget, &nw, &nh);
            if (nw > want) want = nw;
            if (tw > cap_w) cap_w = tw;
        }
    int most = w - 2 * ugfx_px(16) - cap_w - uui_helptip_size() - ugfx_px(18);
    if (most < half) most = half;
    return want < most ? want : most;
}

// The rows of card `which` from (x, y) on, on the ground an opened line draws; the height they take.
static int card(struct rpage *p, struct ugfx_surface *s, int which, int x, int y, int w) {
    struct rpage_card *c = &p->card[which];
    int lh = ugfx_char_h(), rh = row_h(), pad = ugfx_px(16), subs = 0;
    for (int i = 0; i < c->n; i++) subs += c->row[i].sub != 0;
    int sub_h = lh + ugfx_px(6), ground_y = y;
    int h = c->n * rh + subs * sub_h;
    int dw = p->drop_w, ry = ground_y;
    for (int i = 0; i < c->n; i++) {
        const struct rpage_row *r = &c->row[i];
        int ch = utheme_control_h(), dx = x + w - pad - dw, cw = dx - ugfx_px(8) - (x + pad), ds = uui_helptip_size();
        int has = p->help && p->help_text && p->help_text(r->caption) && p->nhelp < RPAGE_HELPS;
        if (s) {
            if (ry > ground_y) ugfx_fill_rect(s, x + 1, ry, w - 2, 1, line());
            ugfx_draw_string_elided(s, x + pad, ry + (rh - lh) / 2, cw - (has ? ds + ugfx_px(6) : 0), r->caption,
                                    r->dim ? dim() : UTHEME_TEXT, UTHEME_CARD);
        }
        if (has) {
            int hx = x + pad + ugfx_text_width(r->caption) + ugfx_px(6), hy = ry + (rh - ds) / 2, k = p->nhelp++;
            if (hx + ds > dx - ugfx_px(4)) hx = dx - ugfx_px(4) - ds;
            // The bubble hangs from where its ? was: one whose row moved, or is another program's, comes down.
            if (p->help->key == k && (p->helps[k].cap != r->caption || p->helps[k].y != hy)) uui_helptip_close(p->help);
            p->helps[k].cap = r->caption; p->helps[k].x = hx; p->helps[k].y = hy;
            if (s) uui_helptip_draw_button(s, p->help, k, hx, hy);
        }
        place(r->control, dx, ry + (rh - ch) / 2, dw, ch);
        ry += rh;
        if (r->sub) {
            if (s) ugfx_draw_string_elided(s, x + pad, ry - ugfx_px(2), w - 2 * pad, r->sub, dim(), UTHEME_CARD);
            ry += sub_h;
        }
    }
    return h;
}

// --- a line that opens ----------------------------------------------------------------------------------------

static int line_h(void) { return utheme_control_h() + ugfx_px(20); }

// The line itself: its icon, its name, what is behind it in a few words, and an arrow.
static void line_head(struct rpage *p, struct ugfx_surface *s, int which, int x, int y, int w) {
    const struct rpage_line *l = &p->line[which];
    int pad = ugfx_px(16), lh = ugfx_char_h(), h = line_h(), ty = y + (h - lh) / 2, right = x + w - pad - ugfx_px(12);
    // Before the line's own place: what is hit first is the link.
    if (l->open && l->link) {
        right -= ugfx_px(16) + ugfx_text_width(l->link);
        link_word(p, s, right, ty, l->link, l->act, UTHEME_CARD);
    }
    int k = add_hot(p, x + 1, y + 1, w - 2, h - 2, RPAGE_ACT_LINE + which);
    if (!s) return;
    uint32_t bg = k >= 0 && k == p->hover ? uui_state_bg(UTHEME_CARD, UUI_STATE_HOVER) : UTHEME_CARD;
    if (bg != UTHEME_CARD) uui_fill_round_rect(s, x + 3, y + 3, w - 6, h - 6, ugfx_px(6), bg);
    const struct uimg *ico = icon_get(l->icon, lh + ugfx_px(3));
    int tx = x + pad;
    if (ico) {
        ugfx_blit_alpha(s, tx, y + (h - ico->h) / 2, ico->w, ico->h, ico->px, ico->w);
        tx += ico->w + ugfx_px(12);
    }
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int hw = ugfx_text_width(l->head);
    ugfx_draw_string(s, tx, ty, l->head, UTHEME_TEXT, bg);
    ugfx_set_font(was);
    tx += hw + ugfx_px(14);
    ugfx_draw_string_elided(s, tx, ty, right - ugfx_px(14) - tx, l->text, dim(), bg);
    if (l->open && l->link) link_word(p, s, right, ty, l->link, 0, bg);   // over the line's hover ground
    uui_draw_chevron(s, x + w - pad - ugfx_px(5), y + h / 2, ugfx_px(10), l->open, UTHEME_TEXT);
}

// What an opened line shows under itself.
static int line_body(struct rpage *p, struct ugfx_surface *s, int which, int x, int y, int w) {
    if (which == RPAGE_SETTINGS) {
        int two = w >= 2 * ugfx_px(COL_MIN), col = two ? w / 2 : w;
        p->drop_w = drop_width(p, col);
        int a = card(p, s, RPAGE_LEFT, x, y, col);
        if (!two && s && p->card[RPAGE_RIGHT].n) ugfx_fill_rect(s, x + 1, y + a, w - 2, 1, line());
        int b = p->card[RPAGE_RIGHT].n ? card(p, s, RPAGE_RIGHT, two ? x + col : x, two ? y : y + a, w - (two ? col : 0)) : 0;
        int h = !two ? a + b : a > b ? a : b;
        if (two && s) ugfx_fill_rect(s, x + col, y, 1, h, line());
        return h;
    }
    int pad = ugfx_px(16), lh = ugfx_char_h(), gap = ugfx_px(14), rh = row_h(), cy = y;
    if (s) ugfx_draw_string_elided(s, x + pad, cy + (rh - lh) / 2, w - 2 * pad, p->path, UTHEME_TEXT, UTHEME_CARD);
    cy += rh;
    if (p->nlink) {
        int lx = x + pad, ty = cy + (rh - lh) / 2;
        if (s) ugfx_fill_rect(s, x + 1, cy, w - 2, 1, line());
        for (int i = 0; i < p->nlink; i++) {
            if (i) {
                if (s) ugfx_fill_rect(s, lx + gap, ty - ugfx_px(2), 1, lh + ugfx_px(4), UTHEME_SEPARATOR);
                lx += 2 * gap + 1;
            }
            lx += link_word(p, s, lx, ty, p->link[i].text, p->link[i].act, UTHEME_CARD);
        }
        cy += rh;
    }
    if (p->card[RPAGE_DRIVES].n) {
        if (s) ugfx_fill_rect(s, x + 1, cy, w - 2, 1, line());
        p->drop_w = drop_width(p, w);
        cy += card(p, s, RPAGE_DRIVES, x, cy, w);
    }
    return cy - y;
}

static int open_line(struct rpage *p, struct ugfx_surface *s, int which, int x, int y, int w) {
    int hh = line_h(), h = hh;
    if (p->line[which].open) {                   // measured first: the frame is under what is in it
        int hot = p->nhot, help = p->nhelp;
        h += line_body(p, 0, which, x, y + hh, w);
        p->nhot = hot;
        p->nhelp = help;
    }
    if (s) uui_card_frame(s, x, y, w, h, ugfx_px(8), UTHEME_SEPARATOR, UTHEME_CARD);
    line_head(p, s, which, x, y, w);
    if (p->line[which].open) {
        if (s) ugfx_fill_rect(s, x + 1, y + hh, w - 2, 1, line());
        line_body(p, s, which, x, y + hh, w);
    }
    p->line[which].y = y - p->y;
    p->line[which].h = h;
    return h;
}

// --- the walk -----------------------------------------------------------------------------------------------

static int walk(struct rpage *p, struct ugfx_surface *s) {
    int w = p->view_w - uui_sbar_width(), m = margin(), gap = ugfx_px(18), y = p->y;
    if (!s) for (int i = 0; i < p->nitems; i++) p->items[i].hidden = 1;
    p->nhot = p->nhelp = 0;
    if (w < 1 || !p->title) return 0;
    y += band(p, s, y, w) + gap;
    int x = p->x + m, cw = p->view_w - 2 * m;             // the scroll bar runs in the right margin
    for (int i = 0; i < p->nnotice; i++) y += notice(p, s, &p->notice[i], x, y, cw) + ugfx_px(10);
    if (p->nnotice) y += gap - ugfx_px(10);
    if (p->about.on) y += about(p, s, x, y, cw) + ugfx_px(14);
    for (int i = 0; i < RPAGE_LINES; i++)
        if (p->line[i].head) y += open_line(p, s, i, x, y, cw) + ugfx_px(14);
    if (p->help && p->help->key >= p->nhelp) uui_helptip_close(p->help);
    return y - p->y;
}

int rpage_measure(struct rpage *p, int view_w, int view_h) {
    int was = p->natural_h;
    p->view_w = view_w;
    p->view_h = view_h;
    p->natural_h = walk(p, 0);
    return p->natural_h != was;
}

int rpage_take(struct rpage *p) {
    int t = p->taken;
    p->taken = 0;
    return t;
}

// --- the widget ----------------------------------------------------------------------------------------------

static void natural(const void *w, int *ow, int *oh) { *ow = 0; *oh = ((const struct rpage *)w)->natural_h; }

static void geometry(void *w, int x, int y, int width, int height) {
    struct rpage *p = w;
    p->x = x; p->y = y; p->w = width; p->h = height;
    walk(p, 0);
}

static void bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct rpage *p = w;
    *x = p->x; *y = p->y; *ow = p->w; *oh = p->h;
}

static struct uui_item *children(void *w, int *n) {
    struct rpage *p = w;
    *n = p->nitems;
    return p->items;
}

static void paint(struct ugfx_surface *s, void *w) { walk(w, s); }

// Run's triangle, over the button: a uui_button shows a label or an icon, never both.
static void paint_over(struct ugfx_surface *s, void *w) {
    const struct rpage *p = w;
    if (!p->run || p->run->hidden || !p->title) return;
    const struct uui_button *b = p->run->widget;
    int d = ugfx_char_h();
    const struct uimg *g = icon_get("tb-play", d);   // where the label's em space is
    if (!g) return;
    uint32_t ink = b->disabled ? uui_state_bg(INK, UUI_STATE_DISABLED) : INK;
    const struct ugfx_font *was = b->font ? ugfx_set_font(b->font) : 0;
    int lw = ugfx_text_width(b->label);
    if (was) ugfx_set_font(was);
    ugfx_blit_tinted(s, b->x + (b->w - lw) / 2 - ugfx_px(3), b->y + (b->h - g->h) / 2, g->w, g->h, g->px, g->w, ink);
}

static int hit(const void *w, int cx, int cy) {
    const struct rpage *p = w;
    return uui_hit(p->x, p->y, p->w, p->h, cx, cy);
}

static int hot_at(const struct rpage *p, int cx, int cy) {
    for (int i = 0; i < p->nhot; i++)
        if (uui_hit(p->hot[i].x, p->hot[i].y, p->hot[i].w, p->hot[i].h, cx, cy)) return i;
    return -1;
}

static int help_at(const struct rpage *p, int cx, int cy) {
    int d = uui_helptip_size();
    for (int i = 0; i < p->nhelp; i++)
        if (uui_hit(p->helps[i].x - 2, p->helps[i].y - 2, d + 4, d + 4, cx, cy)) return i;
    return -1;
}

// ARMED on the press, done on a release over the same place.
static int press(void *w, int cx, int cy, unsigned mods) {
    struct rpage *p = w;
    (void)mods;
    int k = help_at(p, cx, cy);
    if (k >= 0) { uui_helptip_press(p->help, k); return 1; }
    p->armed = hot_at(p, cx, cy);
    return p->armed >= 0;
}

static int motion(void *w, int cx, int cy, unsigned buttons) {
    struct rpage *p = w;
    (void)buttons;
    int was = p->hover;
    p->hover = cx == UUI_NOWHERE ? -1 : hot_at(p, cx, cy);
    return p->hover != was;
}

static int release(void *w, int cx, int cy) {
    struct rpage *p = w;
    if (p->help && p->help->armed >= 0) {
        int k = help_at(p, cx, cy), d = uui_helptip_size();
        const char *cap = k >= 0 ? p->helps[k].cap : 0;
        if (uui_helptip_release(p->help, k, k >= 0 ? p->helps[k].x : 0, k >= 0 ? p->helps[k].y : 0, d, d, cap,
                                cap ? p->help_text(cap) : 0))
            ulogf("retrolauncher: help %s\n", cap);
        return 1;
    }
    int k = p->armed;
    p->armed = -1;
    if (k < 0) return 0;
    if (hot_at(p, cx, cy) == k) {
        int act = p->hot[k].act;
        if (act >= RPAGE_ACT_LINE && act < RPAGE_ACT_LINE + RPAGE_LINES) p->line[act - RPAGE_ACT_LINE].open ^= 1;
        p->taken = act;
    }
    return 1;
}

static int cursor(const void *w, int cx, int cy) {
    return hot_at(w, cx, cy) >= 0 ? WIN_CURSOR_HAND : WIN_CURSOR_DEFAULT;
}

const struct uui_widget_ops rpage_ops = {
    .natural_size = natural, .set_geometry = geometry, .bounds = bounds, .children = children,
    .children_begin = paint, .children_end = paint_over, .hit = hit, .press = press, .motion = motion,
    .release = release, .cursor = cursor,
};
