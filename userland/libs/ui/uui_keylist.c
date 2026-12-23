// A shortcut's combinations as keycaps. See ui/uui_keylist.h.
#include "ui/uui_keylist.h"
#include "ui/uui_keycapture.h"   // uui_keycapture_combo(): ONE capture grammar
#include "ui/uui_widget.h"
#include "ui/utheme.h"
#include "ui/uui_primitives.h"
#include "media/icon_cache.h"
#include "base/ulog.h"
#include "keyboard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PROMPT "Press the new shortcut"

// THE PARTS, as one int: the undo button, each keycap's body and its x,
// the + button, and the conflict line's two buttons.
enum { P_NONE = -1, P_UNDO = 0, P_ADD = 100000, P_CANCEL, P_TAKE, P_EMPTY };
#define UNBOUND "None"   // uui_keycapture's word: a blank row reads as one that failed to load
static int p_key(int i) { return 1 + 2 * i; }
static int p_x(int i)   { return 2 + 2 * i; }
static int is_key(int p) { return p >= 1 && p < P_ADD && (p & 1); }
static int is_x(int p)   { return p >= 2 && p < P_ADD && !(p & 1); }
static int key_of(int p) { return (p - 1) / 2; }

static int lh(void)   { return ugfx_char_h() + 2 * UUI_PAD_Y; }
static int gap(void)  { return ugfx_char_w() / 2; }
static int xico(void) { return ugfx_char_h() * 3 / 4; }

// --- the list ------------------------------------------------------------

// Spelled canonically -- "win+e" from a hand-edited file reads Super+E.
static void canon(const char *in, char *out, size_t cap) {
    struct keycombo c;
    if (keycombo_parse(in, &c) && keycombo_format(&c, out, cap)) return;
    snprintf(out, cap, "%s", in);
}

static int grow(struct uui_keylist *k, int need) {
    if (need <= k->cap) return 1;
    int cap = k->cap ? k->cap * 2 : 4;
    while (cap < need) cap *= 2;
    void *p = realloc(k->key, (size_t)cap * sizeof *k->key);
    if (!p) return 0;
    k->key = p;
    k->cap = cap;
    return 1;
}

// Each comma-separated, trimmed, non-empty piece, canonically.
static void parse_into(struct uui_keylist *k, const char *value) {
    k->count = 0;
    for (const char *p = value ? value : ""; *p;) {
        while (*p == ',' || *p == ' ') p++;
        const char *q = p;
        while (*q && *q != ',') q++;
        const char *e = q;
        while (e > p && e[-1] == ' ') e--;
        if (e > p && grow(k, k->count + 1)) {
            char raw[KEYCOMBO_TEXT_MAX];
            size_t n = (size_t)(e - p) < sizeof raw - 1 ? (size_t)(e - p) : sizeof raw - 1;
            memcpy(raw, p, n);
            raw[n] = '\0';
            // "none": unbound on purpose (base/ushortcuts.h), no keycap.
            if (strcasecmp(raw, "none")) {
                canon(raw, k->key[k->count], sizeof k->key[0]);
                k->count++;
            }
        }
        p = q;
    }
}

void uui_keylist_init(struct uui_keylist *k, const char *value, const char *deflt) {
    memset(k, 0, sizeof *k);
    k->armed = k->hover = k->press = -1;
    k->focus = P_ADD;
    k->pending_at = -1;
    if (deflt) {
        // Stored canonically, so the comparison below is of spellings.
        struct uui_keylist tmp;
        memset(&tmp, 0, sizeof tmp);
        parse_into(&tmp, deflt);
        size_t cap = (size_t)(tmp.count + 1) * KEYCOMBO_TEXT_MAX;
        k->deflt = malloc(cap);
        if (k->deflt && !uui_keylist_value(&tmp, k->deflt, cap)) k->deflt[0] = '\0';
        free(tmp.key);
    }
    parse_into(k, value);
}

void uui_keylist_free(struct uui_keylist *k) {
    free(k->key);
    free(k->deflt);
    k->key = 0;
    k->deflt = 0;
    k->count = k->cap = 0;
}

void uui_keylist_set(struct uui_keylist *k, const char *value) {
    uui_keylist_cancel(k);
    parse_into(k, value);
}

int uui_keylist_value(const struct uui_keylist *k, char *out, size_t cap) {
    size_t len = 0;
    if (!cap) return 0;
    out[0] = '\0';
    for (int i = 0; i < k->count; i++) {
        int n = snprintf(out + len, cap - len, "%s%s", i ? ", " : "", k->key[i]);
        if (n < 0 || (size_t)n >= cap - len) { out[0] = '\0'; return 0; }
        len += (size_t)n;
    }
    return 1;
}

static int index_of(const struct uui_keylist *k, const char *combo) {
    char c[KEYCOMBO_TEXT_MAX];
    canon(combo, c, sizeof c);
    for (int i = 0; i < k->count; i++)
        if (!strcmp(k->key[i], c)) return i;
    return -1;
}

int uui_keylist_has(const struct uui_keylist *k, const char *combo) {
    return index_of(k, combo) >= 0;
}

static void remove_at(struct uui_keylist *k, int i) {
    memmove(k->key[i], k->key[i + 1], (size_t)(k->count - i - 1) * sizeof k->key[0]);
    k->count--;
}

int uui_keylist_remove(struct uui_keylist *k, const char *combo) {
    int i = index_of(k, combo);
    if (i < 0) return 0;
    remove_at(k, i);
    return 1;
}

int uui_keylist_is_default(const struct uui_keylist *k) {
    if (!k->deflt) return 1;
    char v[KEYCOMBO_TEXT_MAX * 8];
    return uui_keylist_value(k, v, sizeof v) && !strcmp(v, k->deflt);
}

static void changed(struct uui_keylist *k) {
    if (k->on_change) k->on_change(k->ctx);
}

static void disarm(struct uui_keylist *k) {
    if (k->armed < 0) return;
    k->armed = -1;
    if (k->on_arm) k->on_arm(k->ctx, 0);
}

static void arm(struct uui_keylist *k, int i) {
    int had = k->pending_at >= 0;
    k->pending_at = -1;
    if (k->armed >= 0) disarm(k);
    k->armed = i;
    if (k->on_arm) k->on_arm(k->ctx, 1);
    if (had) changed(k);   // the conflict's line went: the size did too
}

void uui_keylist_cancel(struct uui_keylist *k) {
    int had = k->pending_at >= 0;
    k->pending_at = -1;
    disarm(k);
    if (had) changed(k);
}

void uui_keylist_restore(struct uui_keylist *k) {
    uui_keylist_cancel(k);
    if (!k->deflt) return;
    parse_into(k, k->deflt);
    changed(k);
}

// The value's length with `combo` at `at` (count appends).
static size_t len_with(const struct uui_keylist *k, int at, const char *combo) {
    size_t n = 0;
    for (int i = 0; i < k->count; i++)
        if (i != at) n += strlen(k->key[i]) + (n ? 2 : 0);
    return n + strlen(combo) + (n ? 2 : 0);
}

// Room for one more, however long: + is offered only then.
static int room_for_more(const struct uui_keylist *k) {
    char widest[KEYCOMBO_TEXT_MAX];
    memset(widest, 'x', sizeof widest - 1);
    widest[sizeof widest - 1] = '\0';
    return !k->max_len || len_with(k, k->count, widest) <= k->max_len;
}

// The combination goes in at `at` (count appends).
static void place(struct uui_keylist *k, int at, const char *combo) {
    int dup = index_of(k, combo);
    if (dup >= 0) {
        // Already one of ours: a re-record of a keycap onto another of its
        // own combinations simply drops the one being re-recorded.
        if (at < k->count && dup != at) remove_at(k, at);
        return;
    }
    if (k->max_len && len_with(k, at, combo) > k->max_len) {
        ulogf("keylist: %s refused -- the list would pass %u bytes\n", combo, (unsigned)k->max_len);
        return;
    }
    if (at >= k->count) {
        if (!grow(k, k->count + 1)) return;
        at = k->count++;
    }
    canon(combo, k->key[at], sizeof k->key[0]);
}

// --- layout ----------------------------------------------------------------

struct part { int id, x, y, w, h; };

static int keycap_w(const char *text, int with_x) {
    int w = UUI_PAD_X + ugfx_text_width(text);
    return w + (with_x ? gap() + xico() + UUI_PAD_X / 2 : UUI_PAD_X);
}
static int button_w(const char *text) { return ugfx_text_width(text) + 2 * UUI_PAD_X; }

static int show_undo(const struct uui_keylist *k) { return !uui_keylist_is_default(k); }

static void message(const struct uui_keylist *k, char *out, size_t cap) {
    snprintf(out, cap, "%s is already used by %s.", k->pending, k->owner);
}

// Line 1's parts left to right with their widths; returns its width.
// `out` NULL measures.
static int line1(const struct uui_keylist *k, struct part *out, int *n) {
    int x = 0, h = lh(), c = 0;
#define PUT(pid, pw) do { if (out) out[c] = (struct part){ (pid), x, 0, (pw), h }; c++; x += (pw) + gap(); } while (0)
    if (show_undo(k)) PUT(P_UNDO, h);
    if (!k->count && k->armed < 0 && k->pending_at < 0) PUT(P_EMPTY, ugfx_text_width(UNBOUND));
    for (int i = 0; i < k->count; i++) {
        if (k->armed == i) { PUT(p_key(i), keycap_w(PROMPT, 0)); continue; }
        if (k->pending_at == i) { PUT(p_key(i), keycap_w(k->pending, 0)); continue; }
        int bw = keycap_w(k->key[i], 1);
        PUT(p_key(i), bw);
        // The x sits inside the keycap's right end: its own part, a square.
        if (out) out[c] = (struct part){ p_x(i), x - gap() - UUI_PAD_X / 2 - xico() - gap() / 2,
                                         (h - xico()) / 2 - gap() / 2, xico() + gap(), xico() + gap() };
        c++;
    }
    if (k->armed == k->count) PUT(p_key(k->count), keycap_w(PROMPT, 0));
    else if (k->pending_at == k->count) PUT(p_key(k->count), keycap_w(k->pending, 0));
    else if (room_for_more(k)) PUT(P_ADD, h);
#undef PUT
    if (n) *n = c;
    return x - gap();
}

static int line2_w(const struct uui_keylist *k) {
    char m[160];
    message(k, m, sizeof m);
    return ugfx_char_h() + gap() + ugfx_text_width(m) + 2 * gap() +
           button_w("Cancel") + gap() + button_w("Use it here");
}

// Every part where it is drawn; the count.
static int layout(const struct uui_keylist *k, struct part *out) {
    int n = 0;
    int w1 = line1(k, out, &n);
    int ox = k->x + k->w - w1;
    if (ox < k->x) ox = k->x;
    for (int i = 0; i < n; i++) { out[i].x += ox; out[i].y += k->y; }
    if (k->pending_at >= 0) {
        int y2 = k->y + lh() + gap();
        int bx = k->x + k->w - button_w("Use it here");
        out[n++] = (struct part){ P_TAKE, bx, y2, button_w("Use it here"), lh() };
        bx -= gap() + button_w("Cancel");
        out[n++] = (struct part){ P_CANCEL, bx, y2, button_w("Cancel"), lh() };
    }
    return n;
}

static int parts_max(const struct uui_keylist *k) { return 2 * k->count + 6; }

static int part_at(const struct uui_keylist *k, int cx, int cy) {
    struct part *ps = malloc((size_t)parts_max(k) * sizeof *ps);
    if (!ps) return P_NONE;
    int n = layout(k, ps), hit = P_NONE;
    // The x before its keycap: it lies inside the keycap's rect.
    for (int i = 0; i < n && hit == P_NONE; i++)
        if (is_x(ps[i].id) && uui_hit(ps[i].x, ps[i].y, ps[i].w, ps[i].h, cx, cy)) hit = ps[i].id;
    for (int i = 0; i < n && hit == P_NONE; i++)
        if (uui_hit(ps[i].x, ps[i].y, ps[i].w, ps[i].h, cx, cy)) hit = ps[i].id;
    free(ps);
    return hit;
}

// --- acting ---------------------------------------------------------------

static void take(struct uui_keylist *k) {
    if (k->pending_at < 0) return;
    if (k->on_take) k->on_take(k->ctx, k->pending);
    place(k, k->pending_at, k->pending);
    k->pending_at = -1;
    changed(k);
}

static void act(struct uui_keylist *k, int p) {
    if (p == P_UNDO) { uui_keylist_restore(k); return; }
    if (p == P_ADD) { if (room_for_more(k)) arm(k, k->count); return; }
    if (p == P_CANCEL) { uui_keylist_cancel(k); return; }
    if (p == P_TAKE) { take(k); return; }
    if (is_x(p) && key_of(p) < k->count) {
        uui_keylist_cancel(k);
        remove_at(k, key_of(p));
        changed(k);
        return;
    }
    if (is_key(p)) {
        if (k->armed == key_of(p)) { disarm(k); return; }   // a second click cancels
        if (k->pending_at == key_of(p)) return;
        arm(k, key_of(p));
    }
}

// A combination was pressed while recording.
static void recorded(struct uui_keylist *k, const char *text) {
    int at = k->armed;
    disarm(k);
    int mine = index_of(k, text);
    const char *owner = mine < 0 && k->owner_of ? k->owner_of(k->ctx, text) : 0;
    if (owner && owner[0]) {
        snprintf(k->pending, sizeof k->pending, "%s", text);
        snprintf(k->owner, sizeof k->owner, "%s", owner);
        k->pending_at = at;
        k->focus = P_TAKE;
        changed(k);
        return;
    }
    place(k, at, text);
    changed(k);
}

// --- as a widget ------------------------------------------------------------

static void kl_natural_size(const void *w, int *out_w, int *out_h) {
    const struct uui_keylist *k = w;
    int w1 = line1(k, 0, 0);
    int h = lh();
    if (k->pending_at >= 0) {
        int w2 = line2_w(k);
        if (w2 > w1) w1 = w2;
        h = 2 * lh() + gap();
    }
    if (out_w) *out_w = w1;
    if (out_h) *out_h = h;
}

static void kl_set_geometry(void *w, int x, int y, int width, int height) {
    struct uui_keylist *k = w;
    k->x = x; k->y = y; k->w = width; k->h = height;
}

static void kl_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_keylist *k = w;
    if (x) *x = k->x;
    if (y) *y = k->y;
    if (ow) *ow = k->w;
    if (oh) *oh = k->h;
}

static enum uui_state state_of(const struct uui_keylist *k, int p) {
    if (k->press == p && k->hover == p) return UUI_STATE_PRESSED;
    return k->hover == p ? UUI_STATE_HOVER : UUI_STATE_REST;
}

static void blit_icon(struct ugfx_surface *s, const char *name, int x, int y, int px, uint32_t ink) {
    const struct uimg *ico = icon_get(name, px);
    if (ico) ugfx_blit_tinted(s, x, y, ico->w, ico->h, ico->px, ico->w, ink);
}

static void icon_button(struct ugfx_surface *s, const struct uui_keylist *k, const struct part *p,
                        const char *icon, uint32_t ink) {
    uint32_t bg = uui_state_bg(UTHEME_BUTTON_BG, state_of(k, p->id));
    uui_control_frame(s, p->x, p->y, p->w, p->h, bg, k->focused && k->focus == p->id ? UTHEME_ACCENT : bg);
    int px = ugfx_char_h();
    blit_icon(s, icon, p->x + (p->w - px) / 2, p->y + (p->h - px) / 2, px, ink);
}

static void text_button(struct ugfx_surface *s, const struct uui_keylist *k, const struct part *p,
                        const char *text, int primary) {
    uint32_t base = primary ? UTHEME_ACCENT : UTHEME_BUTTON_BG;
    uint32_t bg = uui_state_bg(base, state_of(k, p->id));
    uui_control_frame(s, p->x, p->y, p->w, p->h, bg,
                      k->focused && k->focus == p->id ? UTHEME_TEXT : bg);
    ugfx_draw_string_clipped(s, p->x + UUI_PAD_X, p->y + (p->h - ugfx_char_h()) / 2,
                             p->w - 2 * UUI_PAD_X, text, primary ? UTHEME_ACCENT_TEXT : UTHEME_TEXT, bg);
}

static void kl_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_keylist *k = w;
    int max = parts_max(k);
    struct part *ps = malloc((size_t)max * sizeof *ps);
    if (!ps) return;
    int n = layout(k, ps);
    uint32_t muted = utheme_current()->text_muted;
    uint32_t warn = utheme_severity(UTHEME_SEV_WARNING);
    for (int i = 0; i < n; i++) {
        const struct part *p = &ps[i];
        if (p->id == P_UNDO) { icon_button(s, k, p, "tb-undo", UTHEME_ACCENT); continue; }
        if (p->id == P_ADD) { icon_button(s, k, p, "tb-plus", UTHEME_TEXT); continue; }
        if (p->id == P_CANCEL) { text_button(s, k, p, "Cancel", 0); continue; }
        if (p->id == P_TAKE) { text_button(s, k, p, "Use it here", 1); continue; }
        if (p->id == P_EMPTY) {
            ugfx_draw_string_clipped(s, p->x, p->y + (p->h - ugfx_char_h()) / 2, p->w, UNBOUND, muted,
                                     UGFX_TRANSPARENT);
            continue;
        }
        if (is_x(p->id)) continue;   // after its keycap, below
        int i_k = key_of(p->id);
        int armed = k->armed == i_k, pending = k->pending_at == i_k;
        const char *text = armed ? PROMPT : pending ? k->pending : k->key[i_k];
        uint32_t fill = armed ? UTHEME_ACCENT : uui_state_bg(UTHEME_WHITE, state_of(k, p->id));
        uint32_t edge = pending ? warn
                      : k->focused && k->focus == p->id ? UTHEME_ACCENT : UTHEME_OUTLINE;
        uui_control_frame(s, p->x, p->y, p->w, p->h, fill, armed ? fill : edge);
        // CLIPPED: the row's width is the layout's to decide.
        int tw = p->w - UUI_PAD_X - (armed || pending ? UUI_PAD_X : gap() + xico() + UUI_PAD_X / 2);
        ugfx_draw_string_clipped(s, p->x + UUI_PAD_X, p->y + (p->h - ugfx_char_h()) / 2, tw, text,
                                 armed ? UTHEME_ACCENT_TEXT : UTHEME_TEXT, fill);
    }
    // Drawn after the keycaps: each x sits on its keycap's face.
    for (int i = 0; i < n; i++) {
        const struct part *p = &ps[i];
        if (!is_x(p->id)) continue;
        int px = xico();
        if (k->hover == p->id)
            uui_fill_round_rect(s, p->x, p->y, p->w, p->h, p->w / 2,
                                uui_state_bg(UTHEME_WHITE, UUI_STATE_HOVER));
        blit_icon(s, "tb-close", p->x + (p->w - px) / 2, p->y + (p->h - px) / 2, px,
                  k->hover == p->id ? UTHEME_TEXT : muted);
    }
    if (k->pending_at >= 0) {
        int y2 = k->y + lh() + gap();
        int x2 = k->x + k->w - line2_w(k);
        if (x2 < k->x) x2 = k->x;
        int px = ugfx_char_h();
        const struct uimg *ico = icon_get("badge-warning", px);
        if (ico) ugfx_blit_alpha(s, x2, y2 + (lh() - px) / 2, ico->w, ico->h, ico->px, ico->w);
        char m[160];
        message(k, m, sizeof m);
        int tx = x2 + px + gap();
        int stop = 0;
        for (int i = 0; i < n; i++) if (ps[i].id == P_CANCEL) stop = ps[i].x - gap();
        ugfx_draw_string_clipped(s, tx, y2 + (lh() - ugfx_char_h()) / 2, stop - tx, m, warn,
                                 UGFX_TRANSPARENT);
    }
    free(ps);
}

static int kl_hit(const void *w, int cx, int cy) {
    const struct uui_keylist *k = w;
    return uui_hit(k->x, k->y, k->w, k->h, cx, cy);
}

static int kl_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_keylist *k = w;
    // ARMED ON THE RELEASE (docs/gui-guidelines.md): the press only aims.
    k->press = part_at(k, cx, cy);
    k->hover = k->press;
    return k->press != P_NONE;
}

static int kl_release(void *w, int cx, int cy) {
    struct uui_keylist *k = w;
    int p = part_at(k, cx, cy), was = k->press;
    k->press = P_NONE;
    if (p == P_NONE || p != was) return was != P_NONE;
    k->focus = p;
    act(k, p);
    return 1;
}

static int kl_motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    struct uui_keylist *k = w;
    int was = k->hover;
    k->hover = uui_hit(k->x, k->y, k->w, k->h, cx, cy) ? part_at(k, cx, cy) : P_NONE;
    return was != k->hover;
}

// The parts the keyboard steps through, in order; the count.
static int focus_order(const struct uui_keylist *k, int *out) {
    struct part *ps = malloc((size_t)parts_max(k) * sizeof *ps);
    if (!ps) return 0;
    int n = layout(k, ps), c = 0;
    for (int i = 0; i < n; i++)
        if (!is_x(ps[i].id) && ps[i].id != P_EMPTY) out[c++] = ps[i].id;
    free(ps);
    return c;
}

static int kl_key(void *w, int key, unsigned mods) {
    struct uui_keylist *k = w;
    if (k->armed >= 0) {
        // ESC CANCELS AND BACKSPACE UNBINDS -- uui_keycapture's pair; here
        // Backspace removes the keycap being recorded.
        if (key == 0x1B) { disarm(k); return 1; }
        if (key == 0x08 && !mods) {
            int at = k->armed;
            disarm(k);
            if (at < k->count) { remove_at(k, at); changed(k); }
            return 1;
        }
        char text[KEYCOMBO_TEXT_MAX];
        if (uui_keycapture_combo(key, mods, text, sizeof text)) recorded(k, text);
        return 1;   // a bare modifier, or nothing spellable: still listening
    }
    if (k->pending_at >= 0) {
        if (key == 0x1B) { uui_keylist_cancel(k); return 1; }
        if (key == '\n' || key == '\r') { take(k); return 1; }
    }
    int *order = malloc((size_t)parts_max(k) * sizeof *order);
    if (!order) return 0;
    int n = focus_order(k, order), at = 0;
    for (int i = 0; i < n; i++) if (order[i] == k->focus) at = i;
    int used = 1;
    if (key == KEY_ARROW_LEFT && at > 0) k->focus = order[at - 1];
    else if (key == KEY_ARROW_RIGHT && at + 1 < n) k->focus = order[at + 1];
    else if ((key == ' ' || key == '\n' || key == '\r') && n) { k->focus = order[at]; act(k, order[at]); }
    else if ((key == KEY_DELETE || key == 0x08) && is_key(k->focus) && key_of(k->focus) < k->count) {
        int at = key_of(k->focus);
        uui_keylist_cancel(k);   // a pending conflict's index would shift under it
        remove_at(k, at);
        changed(k);
    } else used = 0;
    free(order);
    return used;
}

static void kl_set_focused(void *w, int focused) {
    struct uui_keylist *k = w;
    k->focused = focused;
    // LOSING THE FOCUS ENDS THE CAPTURE, as uui_keycapture's does.
    if (!focused) uui_keylist_cancel(k);
}

static int kl_accepts_focus(const void *w) { (void)w; return 1; }

static void kl_describe(const void *w, const struct uui_describe *d) {
    const struct uui_keylist *k = w;
    uui_describe_rect(d, "keylist", k->x, k->y, k->w, k->h);
    char v[KEYCOMBO_TEXT_MAX * 8];
    if (!uui_keylist_value(k, v, sizeof v)) v[0] = '\0';
    uui_describe_str(d, "keylist.value", v);
    uui_describe_str(d, "keylist.state", k->armed >= 0 ? "recording" : k->pending_at >= 0 ? "conflict" : "idle");
    struct part *ps = malloc((size_t)parts_max(k) * sizeof *ps);
    if (!ps) return;
    int n = layout(k, ps);
    // Each keycap and its x by index ("keylist.key 1 x y w h"), the
    // buttons by name -- a test clicks a part, never a computed offset.
    for (int i = 0; i < n; i++) {
        const struct part *p = &ps[i];
        int id = p->id;
        if (id == P_EMPTY) continue;
        if (is_key(id) || is_x(id))
            uui_describe_rect_i(d, is_x(id) ? "keylist.x" : "keylist.key", key_of(id), p->x, p->y, p->w, p->h);
        else
            uui_describe_rect(d, id == P_UNDO ? "keylist.undo" : id == P_ADD ? "keylist.add"
                                 : id == P_CANCEL ? "keylist.cancel" : "keylist.take",
                              p->x, p->y, p->w, p->h);
    }
    free(ps);
}

// EVERY SLOT FILLED AGAINST ui/uui_widget.h (CLAUDE.md).
const struct uui_widget_ops uui_keylist_ops = {
    .natural_size  = kl_natural_size,
    .set_geometry  = kl_set_geometry,
    .bounds        = kl_bounds,
    .draw          = kl_draw,
    .hit           = kl_hit,
    .press         = kl_press,
    .release       = kl_release,
    .motion        = kl_motion,
    .key           = kl_key,
    .set_focused   = kl_set_focused,
    .accepts_focus = kl_accepts_focus,
    .describe      = kl_describe,
};
