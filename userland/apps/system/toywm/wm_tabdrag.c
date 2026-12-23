// Title-bar tabs dragged into another order. See wm_tabdrag.h.
#include "wm_tabdrag.h"
#include "ui/uui_anim.h"
#include "rt/sys.h"

#define SCROLL_NS 250000000ull   // a tab held at the bar's end: one more, four times a second

static struct uui_tabdrag g_drag = { .from = -1 };
static struct wm_ref g_win;
static int g_was_sliding;
static uint64_t g_scroll_ns;     // when the bar may scroll next; 0 while the tab is not at an end

static int tab_w(const void *ctx, int tab) { (void)tab; return ((const struct tab_rects *)ctx)->w; }

static struct uui_tabdrag_strip strip_of(const struct tab_rects *t) {
    return (struct uui_tabdrag_strip){ .x0 = t->x0, .lo = t->first, .shown = t->shown, .total = t->n,
                                       .gap = t->step - t->w, .width = tab_w, .ctx = t };
}

static int is_of(const struct window *w) { return wm_ref_is(g_win, w); }

void wm_tabdrag_begin(struct window *w, int tab, int mx) {
    struct window *was = wm_ref_get(g_win);
    if (was && was != w) wm_damage_titlebar(was);   // its tabs may still be sliding: at rest now
    struct tab_rects t;
    title_tabs(w, &t);
    w->tab_first = t.first;   // the bar stays put when the client answers the select
    g_win = wm_ref_of(w);
    g_scroll_ns = 0;
    uui_tabdrag_press(&g_drag, tab, t.n, mx, title_tab_x(&t, tab));
}

int wm_tabdrag_held(void) { return g_drag.from >= 0; }

int wm_tabdrag_wait_ms(void) {
    if (g_scroll_ns) return UUI_ANIM_FRAME_MS;
    return uui_tabdrag_sliding(&g_drag) ? UUI_ANIM_FRAME_MS : -1;
}

int wm_tabdrag_tab_at(const struct window *w, int slot) {
    return is_of(w) ? uui_tabdrag_tab_at(&g_drag, w->ntabs, slot) : slot;
}

int wm_tabdrag_slot_of(const struct window *w, int i) {
    return is_of(w) ? uui_tabdrag_slot_of(&g_drag, w->ntabs, i) : i;
}

int wm_tabdrag_tab(const struct window *w) { return is_of(w) ? uui_tabdrag_held(&g_drag, w->ntabs) : -1; }

int wm_tabdrag_keep_slot(const struct window *w) { return wm_tabdrag_tab(w) >= 0 ? g_drag.to : w->active_tab; }

int wm_tabdrag_x(const struct window *w, const struct tab_rects *t, int i) {
    int rest = title_tab_x(t, i);
    if (!is_of(w)) return rest;
    struct uui_tabdrag_strip s = strip_of(t);
    return uui_tabdrag_x(&g_drag, &s, i, rest);
}

// The bar scrolls under a tab held against its end, one tab at a time.
static void scroll(struct window *w, const struct tab_rects *t, int mx) {
    int left = mx - g_drag.grab < t->x0, right = mx - g_drag.grab > t->x0 + (t->shown - 1) * t->step;
    int by = left && t->first > 0 ? -1 : right && t->first + t->shown < t->n ? 1 : 0;
    uint64_t now = sys_monotonic_ns();
    if (!by) { g_scroll_ns = 0; return; }
    if (!g_scroll_ns) g_scroll_ns = now + SCROLL_NS;
    if (now < g_scroll_ns) return;
    g_scroll_ns = now + SCROLL_NS;
    w->tab_first = t->first + by;
    g_drag.to += by;   // the slot at that end, still in view
}

// THE COMPOSITOR'S COPY OF THE ORDER changes with the drop, or the old order
// would show until the client has answered. The answer is every tab over
// again (uapp.c), so a client that refuses, or had a label on its way under
// the old index, puts it right.
static void drop(struct window *w, const struct uui_tabdrag_strip *s) {
    int from, to;
    if (!uui_tabdrag_drop(&g_drag, s, &from, &to) || from == to) return;
    uui_tabdrag_move(w->tab, sizeof w->tab[0], from, to);
    uui_tabdrag_move(w->tab_icon, sizeof w->tab_icon[0], from, to);
    w->active_tab = uui_tabdrag_moved_index(w->active_tab, from, to);
    wm_client_send_tab(w, from, WIN_TAB_MOVE | to << WIN_TAB_MOVE_SHIFT);
}

void wm_tabdrag_tick(int mx, uint8_t buttons) {
    struct window *w = wm_ref_get(g_win);
    if (!w) {
        if (g_drag.from >= 0 || g_drag.n) uui_tabdrag_reset(&g_drag);
        g_scroll_ns = 0;
        return;
    }
    int drawn = 0;
    if (g_drag.from >= 0) {
        struct tab_rects t;
        title_tabs(w, &t);
        int was_live = g_drag.live, was_x = g_drag.x, was_to = g_drag.to;   // before a scroll moves `to`
        if (g_drag.live && (buttons & 0x1) && t.arrow_w) {
            scroll(w, &t, mx);
            title_tabs(w, &t);
        }
        struct uui_tabdrag_strip s = strip_of(&t);
        uui_tabdrag_motion(&g_drag, &s, mx);
        drawn = g_drag.live != was_live || g_drag.x != was_x || g_drag.to != was_to;
        if (!(buttons & 0x1)) {
            drawn |= g_drag.live;
            drop(w, &s);
            g_scroll_ns = 0;
        }
    }
    int sliding = uui_tabdrag_sliding(&g_drag);
    if (drawn || sliding || g_was_sliding) {   // and once more, to where they rest
        wm_damage_titlebar(w);
        WM_REDRAW();
    }
    g_was_sliding = sliding;
    if (g_drag.from < 0 && !sliding) g_win = WM_REF_NONE;
}
