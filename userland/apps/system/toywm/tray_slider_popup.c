// See tray_slider_popup.h for what this is and why the write is debounced.
#include "wm_internal.h"
#include "wm_shellbar.h"
#include "tray_slider_popup.h"
#include "wm_tray.h"
#include "ui/uui_primitives.h"   // uui_hit
#include "kapi.h"
#include "rt/sys.h"
#include "wm_conf.h"   // wm_setting_generation(), wm_setting_set()
#include "base/usetting.h"

// INFO rather than GET: the one op that carries the range and the
// `unavailable` sentence beside the value, answered on the frame from the
// settings library's kernel snapshot (base/usetting.h).
static void reload(struct tray_slider_popup *p) {
    struct setting_msg m;
    if (usetting_find(p->setting, &m) < 0) return;
    if (m.imax > m.imin) { p->min = m.imin; p->max = m.imax; }
    uint32_t v;
    if (k_parse_u32(m.value, &v) && (int)v >= p->min && (int)v <= p->max) p->level = (int)v;
    k_strlcpy(p->unavailable, m.unavailable, sizeof p->unavailable);
    if (p->on_level) p->on_level();
}

void tray_slider_init(struct tray_slider_popup *p, const char *icon) {
    p->tray_id = -1;   // not registered yet: on_level must not touch the tray
    p->min = 0; p->max = 100; p->level = 100;
    reload(p);
    p->tray_id = tray_register_icon(icon);
}

void tray_slider_set_level(struct tray_slider_popup *p, int level, int commit_now) {
    if (p->unavailable[0]) return;   // the registry would refuse it anyway
    if (level < p->min) level = p->min;
    if (level > p->max) level = p->max;
    if (level == p->level && !commit_now) return;
    p->level = level;
    p->pending = 1;
    p->pending_at = commit_now ? 0 : sys_monotonic_ns();
    if (p->on_level) p->on_level();
    WM_REDRAW();   // the tray item may show the level
}

static void slider_written(int rc, void *ctx) {
    struct tray_slider_popup *p = ctx;
    p->writing = 0;
    p->written = 1;
    p->refused = rc <= 0;
}

void tray_slider_poll(struct tray_slider_popup *p) {
    int refused = 0;
    if (p->pending) {
        unsigned long long now = sys_monotonic_ns();
        if (p->pending_at != 0 &&
            now - p->pending_at < (unsigned long long)TRAY_SLIDER_COMMIT_MS * 1000000ull)
            return;
        p->pending = 0;
        char v[16];
        k_snprintf(v, sizeof v, "%d", p->level);
        p->writing = 1;
        wm_setting_set(p->setting, v, slider_written, p);   // on the worker
        return;
    }
    // Written: our own write bumps the generation, and adopting it stops the
    // reload below from re-reading what we just wrote. A REFUSED write goes
    // on to the reload, so the item shows what the registry holds.
    if (p->writing) return;
    if (p->written) {
        p->written = 0;
        p->seen_generation = wm_setting_generation();
        refused = p->refused;
        if (!refused) return;
    }
    uint32_t gen = wm_setting_generation();
    if (gen == p->seen_generation && !refused) return;
    p->seen_generation = gen;
    reload(p);
    if (p->on_reload) p->on_reload();
    WM_REDRAW();
}

int tray_slider_wheel(struct tray_slider_popup *p, int mx, int my, int notches) {
    int x, y, w, h;
    if (!notches || wm_shellbar_on() || tray_is_hidden(p->tray_id) || !tray_item_rect(p->tray_id, &x, &y, &w, &h))
        return 0;   // the strip handed to the shell has no tray of ours
    if (!uui_hit(x, y, w, h, mx, my)) return 0;
    tray_slider_set_level(p, p->level + notches * p->step, 0);
    return 1;   // consumed even when unavailable: the notch was aimed here
}
