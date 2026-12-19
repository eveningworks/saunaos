// Auto-hide and Dodge windows: whether the strip is on screen, and the
// slide between -- `desktop.taskbar.visibility` (wm_taskbar.h's enum
// taskbar_visibility). Its own file because it is a concern of its own:
// wm_taskbar.c lays out and routes a strip that may or may not be there,
// and asks taskbar_slide() where.
//
// THE SHAPE: a hiding strip reserves nothing (taskbar_reserved()), so a
// maximized window fills the screen, and slides off its edge until a
// SLIVER is left -- the pointer reaching the screen's edge is then in the
// band, which is what reveals it. Windows' auto-hide and KDE's both work
// so. It comes back at once and goes after a short delay, so a pointer
// crossing the edge on its way to a corner does not flicker it.
#include "wm_internal.h"
#include "wm_taskbar.h"
#include "wm_overlay.h"   // wm_overlay_takes_pointer(), wm_overlay_tray_card_open()
#include "start_menu.h"   // start_menu_open
#include "wm_anim.h"      // WM_ANIM_FRAME_MS, wm_anim_enabled()
#include "base/utween.h"

#define HIDE_DELAY_MS 400
#define SLIDE_MS      180
#define SLIVER        ugfx_px(2)

static enum taskbar_visibility g_vis = TASKBAR_VIS_SHOW;
static int g_slide;           // pixels off its edge: 0 shown
static int g_want = 1;        // where the slide is headed: 1 shown
static struct utween g_tw;
static uint64_t g_leave_ns;   // when the last reason to show ended; 0 = none pending

enum taskbar_visibility taskbar_visibility(void) { return g_vis; }
int taskbar_reserved(void) { return g_vis == TASKBAR_VIS_SHOW ? taskbar_thick : 0; }
int taskbar_slide(void) { return g_vis == TASKBAR_VIS_SHOW ? 0 : g_slide; }
int taskbar_sliding(void) { return utween_active(&g_tw); }

static int hidden_slide(void) {
    int s = taskbar_thick - SLIVER;
    return s > 0 ? s : 0;
}

void taskbar_set_visibility(enum taskbar_visibility v) {
    if (v == g_vis) return;
    g_vis = v;
    // A mode change starts SHOWN, so the person sees where it went; the
    // poll hides it after the delay if nothing holds it.
    g_slide = 0;
    g_want = 1;
    g_tw = (struct utween){ 0 };
    g_leave_ns = 0;
}

// DODGE: a window that would sit under the SHOWN strip -- KDE's "Dodge
// windows", which hides the panel only while something is in its way.
static int window_over_band(void) {
    int was = g_slide;
    g_slide = 0;
    struct urect b;
    taskbar_band(&b);
    g_slide = was;
    for (int i = 0; i < window_count; i++) {
        const struct window *w = windows[i];
        if (w->popup || w->state == WIN_MINIMIZED) continue;
        if (w->x < b.x + b.w && w->x + w->w > b.x && w->y < b.y + b.h && w->y + w->h > b.y)
            return 1;
    }
    return 0;
}

// A reason to be on screen NOW. Start and a tray card reveal it (Super,
// Super+A), as Super's numbers do; the pointer in the band -- the sliver
// while hidden -- does; a fullscreen window keeps it away.
static int wants_shown(void) {
    if (wm_top_covers_screen()) return 0;
    if (start_menu_open || wm_overlay_tray_card_open() || taskbar_numbers()) return 1;
    if (taskbar_band_hit(wm_ptr_x, wm_ptr_y)) return 1;
    if (wm_attention_reveals()) return 1;   // until the asking window is focused
    if (g_vis == TASKBAR_VIS_DODGE && !window_over_band()) return 1;
    return 0;
}

static void slide_to(int target) {
    uint64_t now = wm_frame_ns();
    if (!wm_anim_enabled()) {
        taskbar_damage();
        g_slide = target;
        g_tw = (struct utween){ 0 };
        taskbar_damage();
        return;
    }
    utween_start(&g_tw, g_slide, target, SLIDE_MS, now);
}

void taskbar_autohide_poll(void) {
    if (g_vis == TASKBAR_VIS_SHOW) return;
    int want = wants_shown();
    uint64_t now = wm_frame_ns();
    if (!want && g_want) {
        // A MENU OR CARD HOLDS IT: one opened from the strip must not
        // lose the strip it hangs from. Not the keyboard, a tooltip or
        // peek, which take no pointer and may stay up for good.
        if (wm_overlay_takes_pointer()) { g_leave_ns = 0; return; }
        if (!g_leave_ns) g_leave_ns = now | 1;
        if (now - g_leave_ns < (uint64_t)HIDE_DELAY_MS * 1000000ull) return;
    }
    g_leave_ns = 0;
    if (want == g_want) return;
    g_want = want;
    slide_to(want ? 0 : hidden_slide());
}

void taskbar_autohide_step(void) {
    if (!utween_active(&g_tw)) return;
    int v = utween_value(&g_tw, wm_frame_ns());
    if (v == g_slide) return;
    taskbar_damage();   // where it was ...
    g_slide = v;
    taskbar_damage();   // ... and where it is
}

int taskbar_autohide_wait_ms(void) {
    if (utween_active(&g_tw)) return WM_ANIM_FRAME_MS;
    if (g_leave_ns) {
        uint64_t due = g_leave_ns + (uint64_t)HIDE_DELAY_MS * 1000000ull, now = wm_frame_ns();
        return now >= due ? 0 : (int)((due - now + 999999) / 1000000);
    }
    return -1;
}

void taskbar_autohide_rescale(void) {
    // The thickness moved: a hidden strip stays hidden at the new size,
    // and one sliding off lands there -- not off the screen, sliver and all.
    if (g_vis == TASKBAR_VIS_SHOW || g_want) return;
    if (utween_active(&g_tw)) utween_retarget(&g_tw, hidden_slide(), SLIDE_MS, wm_frame_ns());
    else g_slide = hidden_slide();
}
