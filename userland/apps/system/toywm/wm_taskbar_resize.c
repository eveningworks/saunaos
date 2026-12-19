// Dragging a side taskbar's inner edge to resize it -- Windows 10's
// unlocked taskbar, Plasma's panel edge (wm_taskbar.h). Its own file
// because it is a gesture of its own: wm_taskbar.c lays out a column of
// whatever width taskbar_col_w() says, and this says it while a drag is on.
//
// THE WORK AREA MOVES ONCE, ON RELEASE. During the drag only the band
// follows the pointer (its old and new rects damaged), so a maximized
// window is refitted -- a configure to its client -- once per gesture,
// not once per motion.
#include "wm_internal.h"
#include "wm_taskbar.h"
#include "wm_conf.h"   // wm_setting_set(): written behind
#include "wm_log.h"    // wm_logf()
#include "kapi.h"      // k_snprintf()

static int g_active;
static int g_press_x, g_start_w;

int taskbar_resizing(void) { return g_active; }

int taskbar_resize_zone(int mx, int my) {
    if (!taskbar_vertical() || taskbar_slide() || wm_top_covers_screen()) return 0;
    struct urect b;
    taskbar_band(&b);
    if (my < b.y || my >= b.y + b.h) return 0;
    // THE HANDLE IS THE GAP between the buttons and the band's inner edge,
    // never a fixed width: a short strip's inset is 2 px, and a wider
    // handle would take a button's edge from its click.
    struct taskbar_geom g;
    taskbar_geom(&g);
    int left = taskbar_edge() == TASKBAR_EDGE_LEFT;
    int gap = left ? b.x + b.w - (g.btn_x + g.btn_w) : g.btn_x - b.x;
    if (gap > ugfx_px(6)) gap = ugfx_px(6);
    if (gap < 2) gap = 2;
    if (left) return mx >= b.x + b.w - gap && mx < b.x + b.w;
    return mx >= b.x && mx < b.x + gap;
}

int taskbar_resize_begin(int mx, int my) {
    if (!taskbar_resize_zone(mx, my)) return 0;
    g_active = 1;
    g_press_x = mx;
    g_start_w = taskbar_col_w();
    return 1;
}

// SNAPS between the two useful widths: below the wide minimum a column
// is the icon column (as tall rows are wide), never a wide strip of
// icons with nothing beside them.
static int dragged_w(int mx) {
    int d = taskbar_edge() == TASKBAR_EDGE_LEFT ? mx - g_press_x : g_press_x - mx;
    int w = g_start_w + d;
    int lo = ugfx_px(TASKBAR_W_MIN), hi = ugfx_px(TASKBAR_W_MAX);
    if (hi > screen_w / 2) hi = screen_w / 2;
    if (w < taskbar_wide_min()) w = taskbar_bar_h();
    if (w > hi) w = hi;
    if (w < lo) w = lo;
    return w;
}

static void written(int rc, void *ctx) {
    (void)ctx;
    if (rc < 0) wm_logf("taskbar: desktop.taskbar.width not written (%d)\n", rc);
    taskbar_col_w_set(0, 0);
}

void taskbar_resize_update(int mx, int my, uint8_t buttons) {
    (void)my;
    if (!g_active) return;
    if (buttons & 0x1) {
        taskbar_col_w_set(dragged_w(mx), 0);
        return;
    }
    g_active = 0;
    int w = taskbar_col_w();
    if (w == g_start_w) { taskbar_col_w_set(0, 0); return; }   // a click: nothing moved
    // The setting is the width at 100%, even as its Step= says -- and a
    // wide column stays wide read back: rounding to the step must not
    // drop it below the wide minimum (a release at the snap point lands
    // exactly there).
    int pct = ugfx_scale_pct() > 0 ? ugfx_scale_pct() : 100;
    int v = (w * 100 + pct / 2) / pct;
    v -= v % TASKBAR_H_STEP;
    if (v < TASKBAR_W_MIN) v = TASKBAR_W_MIN;
    if (v > TASKBAR_W_MAX) v = TASKBAR_W_MAX;
    while (w >= taskbar_wide_min() && ugfx_px(v) < taskbar_wide_min() && v + TASKBAR_H_STEP <= TASKBAR_W_MAX)
        v += TASKBAR_H_STEP;
    char buf[12];
    k_snprintf(buf, sizeof buf, "%d", v);
    taskbar_col_w_set(ugfx_px(v), 1);   // what will be read back, so nothing moves when it is
    // Not queued: let the live width go, and the poll puts back the setting's.
    if (!wm_setting_set("desktop.taskbar.width", buf, written, 0)) taskbar_col_w_set(0, 0);
    wm_layout_changed();
}
