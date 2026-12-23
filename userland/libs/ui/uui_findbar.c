// The find control. See ui/uui_findbar.h for the contract.
#include "ui/uui_findbar.h"
#include "ui/uui_primitives.h"
#include "ui/uui_describe.h"
#include "ui/utheme.h"
#include "ui/ugfx.h"
#include "media/icon_cache.h"
#include "keyboard.h"
#include <stdio.h>
#include <string.h>

// Every measurement is font-derived (docs/gui-guidelines.md).
static int pad(void)   { return ugfx_char_w() / 2 + 2; }
static int btn_w(void) { return ugfx_char_h() + 4; }
static int lens_w(void) { return ugfx_char_h() + 2; }
// "999 of 999" is the widest the readout gets; "No results" is close.
static int count_w(void) { return ugfx_text_width("No results") + ugfx_char_w(); }

#define ROW_BTNS 3   // up, down, close: every bar's

static int case_w(const struct uui_findbar *f) { return f->can_replace ? btn_w() + 4 : 0; }
static int more_w(const struct uui_findbar *f) { return f->can_replace ? btn_w() : 0; }
static int word_w(const char *label) { return ugfx_text_width(label) + 2 * ugfx_char_w(); }
static int row_h(void) { return utheme_control_h() + 2 * pad(); }

void uui_findbar_init(struct uui_findbar *f) {
    memset(f, 0, sizeof *f);
    uui_textbox_init(&f->field, "");
    f->field.placeholder = "Find";
    uui_textbox_init(&f->with, "");
    f->with.placeholder = "Replace with";
    f->hovered = f->pressed = -1;
}

// The pieces of the first row, left to right: chevron, lens, field, readout,
// Aa, up, down, close. ONE derivation, which draw, hit and the test rects
// all call.
static void layout(const struct uui_findbar *f, int *fx, int *fw, int *cx, int *bx) {
    int p = pad();
    int right = f->x + f->w - p;
    *bx = right - ROW_BTNS * btn_w();
    *cx = *bx - case_w(f) - count_w();
    *fx = f->x + p + more_w(f) + lens_w();
    *fw = *cx - p - *fx;
    if (*fw < ugfx_char_w() * 4) *fw = ugfx_char_w() * 4;
}

void uui_findbar_set_geometry(struct uui_findbar *f, int x, int y, int w, int h) {
    f->x = x; f->y = y; f->w = w; f->h = h;
    int fx, fw, cx, bx;
    layout(f, &fx, &fw, &cx, &bx);
    int fh = utheme_control_h(), first = f->replacing ? row_h() : h;
    uui_textbox_set_geometry(&f->field, fx, y + (first - fh) / 2, fw, fh);
    // The replacement ends where its two buttons begin.
    int all = x + w - pad() - word_w("Replace all"), one = all - pad() - word_w("Replace");
    int ww = one - pad() - fx;
    if (ww < ugfx_char_w() * 4) ww = ugfx_char_w() * 4;
    uui_textbox_set_geometry(&f->with, fx, y + row_h() - pad() / 2, ww, fh);
}

void uui_findbar_natural_size(const struct uui_findbar *f, int *out_w, int *out_h) {
    *out_w = ugfx_char_w() * 22 + more_w(f) + lens_w() + count_w() + case_w(f) + ROW_BTNS * btn_w() + 3 * pad();
    *out_h = row_h() + (f->replacing ? utheme_control_h() + pad() / 2 : 0);
}

int uui_findbar_button_rect(const struct uui_findbar *f, int which,
                            int *x, int *y, int *w, int *h) {
    if (which < 0 || which >= UUI_FB_BUTTONS) return 0;
    if (which >= UUI_FB_CASE && !f->can_replace) return 0;
    if (which >= UUI_FB_ONE && !f->replacing) return 0;
    int fx, fw, cx, bx, first = f->replacing ? row_h() : f->h;
    layout(f, &fx, &fw, &cx, &bx);
    *w = *h = btn_w();
    *y = f->y + (first - *h) / 2;
    if (which < ROW_BTNS) *x = bx + which * btn_w();
    else if (which == UUI_FB_CASE) *x = bx - case_w(f);
    else if (which == UUI_FB_MORE) *x = f->x + pad() / 2;
    else {
        int all = f->x + f->w - pad() - word_w("Replace all");
        *w = word_w(which == UUI_FB_ALL ? "Replace all" : "Replace");
        *x = which == UUI_FB_ALL ? all : all - pad() - *w;
        *y = f->with.y;
        *h = utheme_control_h();
    }
    return 1;
}

static int button_at(const struct uui_findbar *f, int px, int py) {
    for (int i = 0; i < UUI_FB_BUTTONS; i++) {
        int x, y, w, h;
        if (uui_findbar_button_rect(f, i, &x, &y, &w, &h) && uui_hit(x, y, w, h, px, py)) return i;
    }
    return -1;
}

// What needs a match to act on.
static int greyed(const struct uui_findbar *f, int i) {
    return f->matches == 0 && (i == UUI_FB_ONE || i == UUI_FB_ALL);
}

static void to_field(struct uui_findbar *f, int with) {
    uui_textbox_set_active(&f->field, !with);
    uui_textbox_set_active(&f->with, with);
}

void uui_findbar_activate(struct uui_findbar *f) {
    to_field(f, 0);
    uui_textbox_select(&f->field, 0, f->field.len);
}

int uui_findbar_active(const struct uui_findbar *f) { return f->field.active || f->with.active; }

void uui_findbar_release_keys(struct uui_findbar *f) {
    uui_textbox_set_active(&f->field, 0);
    uui_textbox_set_active(&f->with, 0);
}

void uui_findbar_show_replace(struct uui_findbar *f, int on) {
    f->replacing = f->can_replace && on;
    if (!f->replacing && f->with.active) to_field(f, 0);
    f->hovered = -1;
}

const char *uui_findbar_query(const struct uui_findbar *f) {
    return uui_textbox_text(&f->field);
}

const char *uui_findbar_with(const struct uui_findbar *f) { return uui_textbox_text(&f->with); }

enum uui_findbar_event uui_findbar_take(struct uui_findbar *f) {
    enum uui_findbar_event e = (enum uui_findbar_event)f->event;
    f->event = UUI_FIND_NONE;
    return e;
}

int uui_findbar_key(struct uui_findbar *f, int key, unsigned mods) {
    if (key == 0x1B) { f->event = UUI_FIND_CLOSE; return 1; }
    if (key == '\t' && f->replacing && !(mods & (KEY_MOD_CTRL | KEY_MOD_ALT))) {
        int with = !f->with.active;
        to_field(f, with);
        struct uui_textbox *b = with ? &f->with : &f->field;
        uui_textbox_select(b, 0, b->len);
        return 1;
    }
    if (key == '\n' || key == '\r') {
        if (f->with.active) f->event = (mods & KEY_MOD_ALT) ? UUI_FIND_REPLACE_ALL : UUI_FIND_REPLACE;
        else f->event = (mods & KEY_MOD_SHIFT) ? UUI_FIND_PREV : UUI_FIND_NEXT;
        return 1;
    }
    if (f->with.active) return uui_textbox_key_mods(&f->with, key, mods);
    // CHANGED is decided by comparing the text, not by the return value:
    // an arrow key is consumed and changes nothing worth searching again.
    char before[UUI_TEXTBOX_MAX];
    strlcpy(before, f->field.buf, sizeof before);
    if (!uui_textbox_key_mods(&f->field, key, mods)) return 0;
    if (strcmp(before, f->field.buf) != 0) f->event = UUI_FIND_CHANGED;
    return 1;
}

// --- drawing -------------------------------------------------------------

static void draw_chevron(struct ugfx_surface *s, int cx, int cy, int up, uint32_t c) {
    int r = ugfx_char_h() / 5 + 1;
    int dy = up ? -r / 2 : r / 2;
    for (int t = 0; t < 2; t++) {
        ugfx_draw_line(s, cx - r, cy - dy + t, cx, cy + dy + t, c, GEOM_AA);
        ugfx_draw_line(s, cx, cy + dy + t, cx + r, cy - dy + t, c, GEOM_AA);
    }
}

// The chevron that opens the second row: right closed, down open.
static void draw_more(struct ugfx_surface *s, int cx, int cy, int open, uint32_t c) {
    if (open) { draw_chevron(s, cx, cy, 0, c); return; }
    int r = ugfx_char_h() / 5 + 1;
    for (int t = 0; t < 2; t++) {
        ugfx_draw_line(s, cx - r / 2 + t, cy - r, cx + r / 2 + t, cy, c, GEOM_AA);
        ugfx_draw_line(s, cx + r / 2 + t, cy, cx - r / 2 + t, cy + r, c, GEOM_AA);
    }
}

static void draw_cross(struct ugfx_surface *s, int cx, int cy, uint32_t c) {
    int r = ugfx_char_h() / 5;
    for (int t = 0; t < 2; t++) {
        ugfx_draw_line(s, cx - r + t, cy - r, cx + r + t, cy + r, c, GEOM_AA);
        ugfx_draw_line(s, cx + r + t, cy - r, cx - r + t, cy + r, c, GEOM_AA);
    }
}

static void fb_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_findbar *f = w;
    uint32_t bg = UTHEME_CHROME;
    if (f->pill) {
        int r = ugfx_char_h() / 2;
        uui_fill_round_rect(s, f->x, f->y, f->w, f->h, r, UTHEME_OUTLINE);
        uui_fill_round_rect(s, f->x + 1, f->y + 1, f->w - 2, f->h - 2, r - 1, bg);
    } else {
        ugfx_fill_rect(s, f->x, f->y, f->w, f->h, bg);
        ugfx_fill_rect(s, f->x, f->y, f->w, 1, UTHEME_SEPARATOR);
    }

    int fx, fw, cx, bx;
    layout(f, &fx, &fw, &cx, &bx);
    int mid = f->y + (f->replacing ? row_h() : f->h) / 2;

    // The lens: the icon set's when it is there, in the VIEW role.
    const struct uimg *ico = icon_get("tb-find", ugfx_char_h());
    if (ico)
        ugfx_blit_tinted(s, f->x + pad() + more_w(f), mid - ico->h / 2, ico->w, ico->h,
                         ico->px, ico->w, utheme_action(UTHEME_ACT_VIEW));

    uui_textbox_draw(s, &f->field);
    if (f->replacing) uui_textbox_draw(s, &f->with);

    // The readout says nothing until there is a query to report on.
    char cnt[24] = "";
    if (f->field.len) {
        if (f->matches == 0)        strlcpy(cnt, "No results", sizeof cnt);
        else if (f->current > 0)    snprintf(cnt, sizeof cnt, "%d of %d", f->current, f->matches);
        else                        snprintf(cnt, sizeof cnt, "%d found", f->matches);
    }
    uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    ugfx_draw_string_clipped(s, cx + ugfx_char_w() / 2, mid - ugfx_char_h() / 2,
                             count_w() - ugfx_char_w() / 2, cnt,
                             f->matches == 0 ? utheme_action(UTHEME_ACT_DANGER) : dim, bg);

    for (int i = 0; i < UUI_FB_BUTTONS; i++) {
        int x, y, bw, bh;
        if (!uui_findbar_button_rect(f, i, &x, &y, &bw, &bh)) continue;
        enum uui_state st = f->pressed == i ? UUI_STATE_PRESSED : f->hovered == i ? UUI_STATE_HOVER : UUI_STATE_REST;
        if (i == UUI_FB_ONE || i == UUI_FB_ALL) {
            uui_button_draw(s, x, y, bw, bh, i == UUI_FB_ONE ? "Replace" : "Replace all",
                            UTHEME_BUTTON_BG, UTHEME_TEXT, greyed(f, i) ? UUI_STATE_DISABLED : st);
            continue;
        }
        int on = i == UUI_FB_CASE && f->match_case;
        if (on) uui_fill_round_rect(s, x + 1, y + 1, bw - 2, bh - 2, ugfx_char_h() / 4, UTHEME_ACCENT);
        else if (st != UUI_STATE_REST) {
            uui_fill_round_rect(s, x + 1, y + 1, bw - 2, bh - 2, ugfx_char_h() / 4,
                                uui_state_bg(bg, st));
        }
        int ccx = x + bw / 2, ccy = y + bh / 2;
        int none = f->matches == 0;
        uint32_t nav = none ? dim : utheme_action(UTHEME_ACT_NAV);
        if (i == UUI_FB_PREV)      draw_chevron(s, ccx, ccy, 1, nav);
        else if (i == UUI_FB_NEXT) draw_chevron(s, ccx, ccy, 0, nav);
        else if (i == UUI_FB_CLOSE) draw_cross(s, ccx, ccy, UTHEME_TEXT);
        else if (i == UUI_FB_CASE)
            ugfx_draw_string_clipped(s, ccx - ugfx_text_width("Aa") / 2, ccy - ugfx_char_h() / 2, bw, "Aa",
                                     on ? UTHEME_ACCENT_TEXT : UTHEME_TEXT, UGFX_TRANSPARENT);
        else draw_more(s, ccx, ccy, f->replacing, UTHEME_TEXT);
    }
}

// --- input ---------------------------------------------------------------

static int fb_hit(const void *w, int cx, int cy) {
    const struct uui_findbar *f = w;
    return uui_hit(f->x, f->y, f->w, f->h, cx, cy);
}

// `pressed` while the press went to a field rather than a button.
#define FB_FIELD (-2)
#define FB_WITH  (-3)

static int fb_press(void *w, int cx, int cy, unsigned mods) {
    struct uui_findbar *f = w;
    f->pressed = button_at(f, cx, cy);
    if (f->pressed >= 0 && greyed(f, f->pressed)) f->pressed = -1;
    else if (f->pressed < 0 && f->replacing && uui_textbox_hit(&f->with, cx, cy)) {
        to_field(f, 1);
        uui_textbox_ops.press(&f->with, cx, cy, mods);
        f->pressed = FB_WITH;
        return 1;
    }
    if (f->pressed < 0 && uui_textbox_hit(&f->field, cx, cy)) {
        // The FIELD's own press: a click places the caret, a double click
        // takes a word, a triple the whole field, and a drag selects.
        to_field(f, 0);
        uui_textbox_ops.press(&f->field, cx, cy, mods);
        f->pressed = FB_FIELD;
    }
    return 1;
}

static int fb_motion(void *w, int cx, int cy, unsigned buttons) {
    struct uui_findbar *f = w;
    if (f->pressed == FB_FIELD && buttons) return uui_textbox_ops.motion(&f->field, cx, cy, buttons);
    if (f->pressed == FB_WITH && buttons) return uui_textbox_ops.motion(&f->with, cx, cy, buttons);
    int h = button_at(f, cx, cy);
    if (h == f->hovered) return 0;
    f->hovered = h;
    return 1;
}

// A button commits on RELEASE over the button it was pressed on, like
// every other commit in the toolkit (docs/gui-guidelines.md).
static int fb_release(void *w, int cx, int cy) {
    struct uui_findbar *f = w;
    int was = f->pressed;
    f->pressed = -1;
    if (was < 0 || button_at(f, cx, cy) != was) return was >= 0;
    static const unsigned char SAYS[UUI_FB_BUTTONS] = {
        UUI_FIND_PREV, UUI_FIND_NEXT, UUI_FIND_CLOSE, UUI_FIND_CHANGED, UUI_FIND_LAID_OUT,
        UUI_FIND_REPLACE, UUI_FIND_REPLACE_ALL,
    };
    if (was == UUI_FB_CASE) f->match_case = !f->match_case;
    if (was == UUI_FB_MORE) uui_findbar_show_replace(f, !f->replacing);
    f->event = SAYS[was];
    return 1;
}

static int fb_cursor(const void *w, int cx, int cy) {
    const struct uui_findbar *f = w;
    return uui_textbox_hit(&f->field, cx, cy) || (f->replacing && uui_textbox_hit(&f->with, cx, cy))
               ? WIN_CURSOR_TEXT : WIN_CURSOR_DEFAULT;
}

static void ops_natural(const void *w, int *ow, int *oh) { uui_findbar_natural_size(w, ow, oh); }
static void ops_geometry(void *w, int x, int y, int ww, int hh) { uui_findbar_set_geometry(w, x, y, ww, hh); }
static void ops_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_findbar *f = w;
    *x = f->x; *y = f->y; *ow = f->w; *oh = f->h;
}

static void ops_describe(const void *w, const struct uui_describe *d) {
    const struct uui_findbar *f = w;
    static const char *const names[UUI_FB_BUTTONS] = { "prev", "next", "close", "case", "more", "replace", "replace_all" };
    for (int i = 0; i < UUI_FB_BUTTONS; i++) {
        int x, y, bw, bh;
        if (uui_findbar_button_rect(f, i, &x, &y, &bw, &bh)) uui_describe_rect(d, names[i], x, y, bw, bh);
    }
    uui_describe_rect(d, "field", f->field.x, f->field.y, f->field.w, f->field.h);
    if (f->replacing) uui_describe_rect(d, "with", f->with.x, f->with.y, f->with.w, f->with.h);
    uui_describe_int(d, "matches", f->matches);
    uui_describe_int(d, "current", f->current);
}

// The inner field's, for the shared edit menu (ui/uui_widget.h).
static int findbar_edit_target(void *w, int cx, int cy, struct uui_edit_target *out) {
    struct uui_findbar *p = (struct uui_findbar *)w;
    if (p->replacing && uui_textbox_hit(&p->with, cx, cy)) return uui_textbox_edit_target(&p->with, cx, cy, out);
    return uui_textbox_edit_target(&p->field, cx, cy, out);
}

const struct uui_widget_ops uui_findbar_ops = {
    .natural_size = ops_natural,
    .set_geometry = ops_geometry,
    .bounds       = ops_bounds,
    .draw         = fb_draw,
    .hit          = fb_hit,
    .press        = fb_press,
    .motion       = fb_motion,
    .release      = fb_release,
    .cursor       = fb_cursor,
    .describe     = ops_describe,
    .edit_target = findbar_edit_target,
};
