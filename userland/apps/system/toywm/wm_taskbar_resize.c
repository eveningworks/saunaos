// Dragging the taskbar's inner edge to resize it -- Windows 10's unlocked
// taskbar, Plasma's panel edge (wm_taskbar.h). Its own file because it is
// a gesture of its own: wm_taskbar.c lays out a strip of whatever
// thickness it is told, and this tells it while a drag is on -- a
// column's width (`desktop.taskbar.width`) or a row's height
// (`desktop.taskbar.height`), by the edge.
//
// THE WORK AREA MOVES ONCE, ON RELEASE. During the drag only the band
// follows the pointer (its old and new rects damaged), so a maximized
// window is refitted -- a configure to its client -- once per gesture,
// not once per motion.
#include "wm_internal.h"
#include "wm_taskbar.h"
#include "wm_conf.h"   // wm_setting_set(): written behind
#include "wm_log.h"    // wm_logf()
#include "ui/uui.h"    // uui_hit()
#include "kapi.h"      // k_snprintf()

static int g_active;
static int g_press, g_start;   // the pointer across the strip at the press, and the thickness then

int taskbar_resizing(void) { return g_active; }

// The pointer's place ACROSS the strip, growing toward the desktop.
static int outward(int mx, int my) {
    switch (taskbar_edge()) {
    case TASKBAR_EDGE_LEFT:  return mx;
    case TASKBAR_EDGE_RIGHT: return -mx;
    case TASKBAR_EDGE_TOP:   return my;
    default:                 return -my;
    }
}

static int thickness(void) { return taskbar_vertical() ? taskbar_col_w() : taskbar_bar_h(); }

int taskbar_resize_zone(int mx, int my) {
    if (taskbar_locked() || taskbar_slide() || wm_top_covers_screen()) return 0;
    struct urect b;
    taskbar_band(&b);
    if (!uui_hit(b.x, b.y, b.w, b.h, mx, my)) return 0;
    // THE HANDLE IS THE GAP between the buttons and the band's inner edge,
    // never a fixed width: a short strip's inset is 2 px, and a wider
    // handle would take a button's edge from its click.
    struct taskbar_geom g;
    taskbar_geom(&g);
    int gap;
    switch (taskbar_edge()) {
    case TASKBAR_EDGE_LEFT:  gap = b.x + b.w - (g.btn_x + g.btn_w); break;
    case TASKBAR_EDGE_RIGHT: gap = g.btn_x - b.x; break;
    case TASKBAR_EDGE_TOP:   gap = b.y + b.h - (g.btn_y + g.btn_h); break;
    default:                 gap = g.btn_y - b.y; break;
    }
    if (gap > ugfx_px(6)) gap = ugfx_px(6);
    if (gap < 2) gap = 2;
    switch (taskbar_edge()) {
    case TASKBAR_EDGE_LEFT:  return mx >= b.x + b.w - gap;
    case TASKBAR_EDGE_RIGHT: return mx < b.x + gap;
    case TASKBAR_EDGE_TOP:   return my >= b.y + b.h - gap;
    default:                 return my < b.y + gap;
    }
}

int taskbar_resize_begin(int mx, int my) {
    if (!taskbar_resize_zone(mx, my)) return 0;
    g_active = 1;
    g_press = outward(mx, my);
    g_start = thickness();
    return 1;
}

// A COLUMN SNAPS between its two useful widths: below the wide minimum it
// is the icon column (as wide as a row is tall), never a wide strip of
// icons with nothing beside them. A ROW's height is free within its bounds.
static int dragged(int mx, int my) {
    int t = g_start + outward(mx, my) - g_press;
    int lo, hi;
    if (taskbar_vertical()) {
        lo = ugfx_px(TASKBAR_W_MIN);
        hi = ugfx_px(TASKBAR_W_MAX);
        if (hi > screen_w / 2) hi = screen_w / 2;
        if (t < taskbar_wide_min()) t = taskbar_bar_h();
    } else {
        lo = ugfx_px(TASKBAR_H_MIN);
        hi = ugfx_px(TASKBAR_H_MAX);
    }
    if (t > hi) t = hi;
    if (t < lo) t = lo;
    return t;
}

static void written(int rc, void *ctx) {
    (void)ctx;
    if (rc < 0) wm_logf("taskbar: its new thickness was not written (%d)\n", rc);
    taskbar_thick_set(0, 0);
}

void taskbar_resize_update(int mx, int my, uint8_t buttons) {
    if (!g_active) return;
    if (buttons & 0x1) {
        taskbar_thick_set(dragged(mx, my), 0);
        return;
    }
    g_active = 0;
    int vert = taskbar_vertical();
    int t = thickness();
    if (t == g_start) { taskbar_thick_set(0, 0); return; }   // a click: nothing moved
    // The setting is the thickness at 100%, even as its Step= says -- and
    // a wide column stays wide read back: rounding to the step must not
    // drop it below the wide minimum (a release at the snap point lands
    // exactly there).
    int pct = ugfx_scale_pct() > 0 ? ugfx_scale_pct() : 100;
    int lo = vert ? TASKBAR_W_MIN : TASKBAR_H_MIN, hi = vert ? TASKBAR_W_MAX : TASKBAR_H_MAX;
    int v = (t * 100 + pct / 2) / pct;
    v -= v % TASKBAR_H_STEP;
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    while (vert && t >= taskbar_wide_min() && ugfx_px(v) < taskbar_wide_min() && v + TASKBAR_H_STEP <= hi)
        v += TASKBAR_H_STEP;
    char buf[12];
    k_snprintf(buf, sizeof buf, "%d", v);
    taskbar_thick_set(ugfx_px(v), 1);   // what will be read back, so nothing moves when it is
    // Not queued: let the live thickness go, and the poll puts back the setting's.
    if (!wm_setting_set(vert ? "desktop.taskbar.width" : "desktop.taskbar.height", buf, written, 0))
        taskbar_thick_set(0, 0);
    wm_layout_changed();
}
