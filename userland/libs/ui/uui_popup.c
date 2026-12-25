// The popup-surface seam -- see ui/uui_popup.h. One provider per
// process, installed by uapp; no widget owns it.
#include "ui/uui_popup.h"
#include "ui/utheme.h"
#include "ui/ustyle.h"
#include "ui/uui_primitives.h"

static const struct uui_popup_ops *g_ops;
static void *g_ctx;
static uui_glass_painter g_glass;

void uui_popup_set_glass(uui_glass_painter fn) { g_glass = fn; }
uui_glass_painter uui_popup_glass(void) { return g_glass; }

void uui_popup_set_provider(const struct uui_popup_ops *ops, void *ctx) {
    g_ops = ops;
    g_ctx = ctx;
}

int uui_popup_open(int ax, int ay, int aw, int ah, int w, int h, int gravity,
                   unsigned flags, void (*done)(void *owner), void *owner,
                   int *out_x, int *out_y) {
    if (!g_ops || !g_ops->open) return 0;
    return g_ops->open(g_ctx, ax, ay, aw, ah, w, h, gravity, flags, done, owner,
                       out_x, out_y);
}

int uui_popup_max_h(void) {
    return g_ops && g_ops->max_h ? g_ops->max_h(g_ctx) : 0;
}

void uui_popup_close(int id) {
    if (id > 0 && g_ops && g_ops->close) g_ops->close(g_ctx, id);
}

struct ugfx_surface *uui_popup_surface(int id) {
    if (id <= 0 || !g_ops || !g_ops->surface) return 0;
    return g_ops->surface(g_ctx, id);
}

int uui_popup_radius(void) {
    int r = utheme_radius(UTHEME_R_POPUP);
    return r < 0 ? 0 : r;   // no preset rounds a popup fully
}

// A theme that draws its menus draws them on its chrome, and a card beside
// one is the same surface.
uint32_t uui_popup_bg(void) {
    return ustyle_face(USTYLE_MENU, UUI_STATE_REST) ? UTHEME_CHROME : ugfx_blend(UTHEME_WHITE, UTHEME_CHROME, 40);
}
uint32_t uui_popup_border(void) { return ugfx_blend(UTHEME_SEPARATOR, UTHEME_WHITE, 48); }

void uui_popup_card(struct ugfx_surface *s, int x, int y, int w, int h) {
    const struct ustyle_face *f = ustyle_face(USTYLE_MENU, UUI_STATE_REST);
    if (f) { ustyle_draw(s, f, x, y, w, h, uui_popup_bg()); return; }
    int r = uui_popup_radius();
    uui_fill_round_rect(s, x, y, w, h, r, uui_popup_border());
    uui_fill_round_rect(s, x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : 0, uui_popup_bg());
}
