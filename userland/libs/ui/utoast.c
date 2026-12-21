// See ui/utoast.h. The T2 compact toast: the flyouts' card, an icon, a bold
// title with its age, two lines of sentence and link-style actions, with a
// line along its foot for the time it has left.
#include "ui/utoast.h"
#include "ui/uui.h"
#include "ui/uui_label.h"    // uui_label_wrap_next() -- the sentence wraps
#include "ui/uui_popup.h"    // uui_popup_bg(): the flyouts' card
#include "ui/utheme.h"
#include "media/icon_cache.h"
#include <stdio.h>
#include <string.h>

static int pad(void)     { return ugfx_char_h() * 2 / 3; }
static int card_w(void)  { return ugfx_char_advance('n') * 44; }
static int icon_sz(void) { return ugfx_char_h() * 2; }
// The sentence's width beside the icon: the drawing wraps it in this.
static int sentence_w(void) { return card_w() - 3 * pad() - icon_sz(); }

int utoast_picture_w(void) { return card_w() - 2 * pad(); }

int utoast_sub_fits(const char *sub) {
    char line[WIN_NOTIFY_BODY_MAX];
    if (!sub || strlen(sub) >= sizeof line) return 0;
    const char *rest = uui_label_wrap_next(sub, sentence_w(), line, sizeof line);
    return !rest || !*rest || ugfx_text_width(rest) <= sentence_w();
}

static int has_box(const struct notify_view_toast *t) {
    for (int b = 0; b < 4; b++) if (t->button[b][0] && (t->style[b] & NOTIFY_TOAST_BOX)) return 1;
    return 0;
}

// A title line and up to two of sentence, then the buttons -- and a file's
// picture above all of it.
void utoast_size(const struct notify_view_toast *t, int *w, int *h) {
    *w = card_w();
    *h = 2 * pad() + 3 * ugfx_char_h() + ugfx_char_h() / 2 + utheme_control_h() + pad();
    if (t->flags & NOTIFY_TOAST_PICTURE) {
        *h -= ugfx_char_h();                         // one line of sentence is enough
        if (t->thumb_w > 0 && t->thumb_h > 0) *h += t->thumb_h + pad();
    }
    if (has_box(t)) *h += ugfx_char_h() + pad() / 2;   // the "Always allow" box
}

static int label_w(const char *s) { return ugfx_text_width(s) + 2 * ugfx_char_w(); }

void utoast_layout(const struct notify_view_toast *t, int r[5][4]) {
    memset(r, 0, sizeof(int) * 5 * 4);
    int cw, ch;
    utoast_size(t, &cw, &ch);
    if (!(t->flags & NOTIFY_TOAST_COUNTDOWN)) {   // a countdown stands there; Deny is the close
        int s = ugfx_char_h() + 4;
        r[0][0] = cw - s - pad() / 2; r[0][1] = pad() / 2; r[0][2] = r[0][3] = s;
    }
    int bh = utheme_control_h(), by = ch - pad() - bh;
    // The whole line is the box's target, as a check box's label is.
    for (int b = 0; b < 4; b++) {
        if (!t->button[b][0] || !(t->style[b] & NOTIFY_TOAST_BOX)) continue;
        int h = ugfx_char_h() + 4;
        r[b + 1][0] = pad(); r[b + 1][1] = by - pad() / 2 - h; r[b + 1][2] = cw - 2 * pad(); r[b + 1][3] = h;
    }
    if (t->flags & NOTIFY_TOAST_PICTURE) {   // left to right from the left: Open first
        int x = pad();
        for (int b = 0; b < 4; b++) {
            if (!t->button[b][0] || (t->style[b] & NOTIFY_TOAST_BOX)) continue;
            int w = label_w(t->button[b]);
            r[b + 1][0] = x; r[b + 1][1] = by; r[b + 1][2] = w; r[b + 1][3] = bh;
            x += w + pad() / 2;
        }
        return;
    }
    int right = cw - pad();   // right-aligned, the last outermost
    for (int b = 3; b >= 0; b--) {
        if (!t->button[b][0] || (t->style[b] & NOTIFY_TOAST_BOX)) continue;
        int w = label_w(t->button[b]);
        r[b + 1][0] = right - w; r[b + 1][1] = by; r[b + 1][2] = w; r[b + 1][3] = bh;
        right -= w + pad() / 2;
    }
}

static int64_t left_ns(const struct notify_view_toast *t, int64_t now) {
    int64_t l = t->left_ns;
    if (!(t->flags & NOTIFY_TOAST_HELD)) l -= now - t->at_ns;
    return l < 0 ? 0 : l;
}

int utoast_next_ms(const struct notify_view_toast *t) {
    if ((t->flags & NOTIFY_TOAST_TIMED) && !(t->flags & NOTIFY_TOAST_HELD)) return 100;
    if (t->flags & NOTIFY_TOAST_COUNTDOWN) return 250;   // the second turns
    return -1;
}

// A LINK-STYLE ACTION: the label in the accent -- bold for the one the card is
// about, the danger colour for what loses work -- on a hover wash. KDE's
// notification actions, not a row of raised buttons.
static void link_button(struct ugfx_surface *s, const int r[4], const char *label, unsigned style, int hot,
                        uint32_t ground) {
    int x = r[0], y = r[1], w = r[2], h = r[3];
    if (hot) uui_fill_round_rect(s, x, y, w, h, h / 4, uui_state_bg(ground, UUI_STATE_HOVER));
    uint32_t ink = (style & NOTIFY_TOAST_DANGER) ? utheme_action(UTHEME_ACT_DANGER) : utheme_action(UTHEME_ACT_NAV);
    int primary = (style & NOTIFY_TOAST_PRIMARY) != 0;
    const struct ugfx_font *was = primary ? ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD)) : 0;
    int tw = ugfx_text_width(label);
    ugfx_draw_string_clipped(s, x + (w - tw) / 2, y + (h - ugfx_char_h()) / 2, w, label, ink,
                             hot ? uui_state_bg(ground, UUI_STATE_HOVER) : ground);
    if (was) ugfx_set_font(was);
}

static void check_box(struct ugfx_surface *s, const int r[4], const char *label, int on, int hot, uint32_t ground) {
    int box = ugfx_char_h() - 2, bx = r[0], by = r[1] + (r[3] - box) / 2;
    uui_fill_round_rect(s, bx, by, box, box, 3, on ? UTHEME_ACCENT : UTHEME_OUTLINE);
    if (!on) {
        uui_fill_round_rect(s, bx + 1, by + 1, box - 2, box - 2, 2, ground);
    } else {   // the tick
        ugfx_draw_line(s, bx + box / 4, by + box / 2, bx + box / 2 - 1, by + box * 3 / 4, UTHEME_ACCENT_TEXT, GEOM_AA);
        ugfx_draw_line(s, bx + box / 2 - 1, by + box * 3 / 4, bx + box * 3 / 4 + 1, by + box / 4,
                       UTHEME_ACCENT_TEXT, GEOM_AA);
    }
    ugfx_draw_string_clipped(s, bx + box + pad() / 2, r[1] + (r[3] - ugfx_char_h()) / 2, r[2] - box - pad() / 2,
                             label, hot ? UTHEME_ACCENT : UTHEME_TEXT, ground);
}

void utoast_draw(struct ugfx_surface *s, const struct notify_view_toast *t, const uint32_t *thumb,
                 int64_t now) {
    int w, h, r[5][4];
    utoast_size(t, &w, &h);
    utoast_layout(t, r);
    int rad = ugfx_char_h() / 2;
    uint32_t ground = uui_popup_bg(), dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    ugfx_fill_rect(s, 0, 0, w, h, uui_popup_border());
    ugfx_fill_rect(s, 1, 1, w - 2, h - 2, ground);
    int picture = (t->flags & NOTIFY_TOAST_PICTURE) != 0, top = 0;
    if (picture && thumb && t->thumb_w > 0 && t->thumb_h > 0) {
        // The picture, centred, on a hairline frame.
        int px = (w - t->thumb_w) / 2, py = pad() + ugfx_char_h() + 4;
        ugfx_draw_rect(s, px - 1, py - 1, t->thumb_w + 2, t->thumb_h + 2, UTHEME_OUTLINE);
        ugfx_blit(s, px, py, t->thumb_w, t->thumb_h, thumb, t->thumb_w);
        top = py + t->thumb_h;
    }
    int tx, tw;
    if (picture) {   // the title rides ABOVE the picture, the file under it
        tx = pad();
    } else {
        const struct uimg *ico = icon_get(t->icon, icon_sz());
        if (ico) ugfx_blit_alpha(s, pad(), pad(), ico->w, ico->h, ico->px, ico->w);
        tx = pad() + icon_sz() + pad();
    }
    tw = w - pad() - (ugfx_char_h() + 4) - tx;
    if (t->flags & NOTIFY_TOAST_COUNTDOWN) {
        // THE TIME LEFT, where the close box would be: unanswered means
        // denied, and the person should see when.
        int64_t l = left_ns(t, now);
        int left = (int)((l + 999999999ll) / 1000000000ll);
        char cd[8];
        snprintf(cd, sizeof cd, "0:%02d", left);
        int cw = ugfx_text_width(cd);
        ugfx_draw_string(s, w - pad() - cw, pad(), cd, dim, ground);
    } else {
        // THE TIME beside the title -- "now", "2 min".
        int64_t age = (now - t->shown_at) / 1000000000ll;
        char when[16];
        if (age < 60) snprintf(when, sizeof when, "now");
        else snprintf(when, sizeof when, "%d min", (int)(age / 60));
        int ww = ugfx_text_width(when);
        ugfx_draw_string(s, tx + tw - ww, pad(), when, dim, ground);
        tw -= ww + pad() / 2;
    }
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    ugfx_draw_string_elided(s, tx, pad(), tw, t->title, UTHEME_TEXT, ground);
    ugfx_set_font(was);
    // The sentence WRAPS, two lines at most; the second elides.
    const char *rest = t->body;
    int sw = w - pad() - tx, sy = pad() + ugfx_char_h() + ugfx_char_h() / 3;
    if (picture && top) sy = top + pad();
    for (int line = 0; line < (picture ? 1 : 2) && rest && *rest; line++, sy += ugfx_char_h()) {
        char buf[WIN_NOTIFY_BODY_MAX];
        const char *next = line == 0 ? uui_label_wrap_next(rest, sw, buf, sizeof buf) : 0;
        ugfx_draw_string_elided(s, tx, sy, sw, line == 0 ? buf : rest, dim, ground);
        rest = next;
    }
    if (r[0][2]) {
        const int *c = r[0];
        if (t->hot == 0) uui_fill_round_rect(s, c[0], c[1], c[2], c[3], c[3] / 4, uui_state_bg(ground, UUI_STATE_HOVER));
        int cx = c[0] + c[2] / 2, cy = c[1] + c[3] / 2, k = c[3] / 5;
        ugfx_draw_line(s, cx - k, cy - k, cx + k, cy + k, UTHEME_TEXT, GEOM_AA);
        ugfx_draw_line(s, cx + k, cy - k, cx - k, cy + k, UTHEME_TEXT, GEOM_AA);
    }
    for (int b = 0; b < 4; b++) {
        if (!r[b + 1][2]) continue;
        int hot = t->hot == b + 1;
        if (t->style[b] & NOTIFY_TOAST_BOX)
            check_box(s, r[b + 1], t->button[b], (t->style[b] & NOTIFY_TOAST_ON) != 0, hot, ground);
        else
            link_button(s, r[b + 1], t->button[b], t->style[b], hot, ground);
    }
    // THE TIMEOUT LINE: what is left of the card's time, along its foot. A
    // card that stays until answered has none; hovering holds it.
    if ((t->flags & NOTIFY_TOAST_TIMED) && t->all_ns > 0) {
        int64_t l = left_ns(t, now);
        int lw = (int)((int64_t)(w - 2 * rad) * l / t->all_ns);
        ugfx_fill_rect(s, rad, h - 4, w - 2 * rad, 2, uui_popup_border());
        if (lw > 0) ugfx_fill_rect(s, rad, h - 4, lw, 2, UTHEME_ACCENT);
    }
}
