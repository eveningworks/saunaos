// SHOW DESKTOP -- Windows' Win+D and the strip past its clock, KDE's
// Peek at Desktop: every window on the taskbar minimized at once, and the
// same gesture again brings back exactly those, the one in front focused.
//
// **"AGAIN" MEANS NOTHING CAME BACK IN BETWEEN.** Once any window is on
// screen -- one opened, or one brought back by its button -- the next
// gesture shows the desktop afresh instead of restoring a set the person
// has moved on from, which is Windows' rule too. So the state is checked
// when the gesture comes, not tracked by every path that can show a window.
#include "wm_showdesk.h"
#include "wm_internal.h"
#include "wm_taskbar.h"   // taskbar_lists_window()
#include <stdlib.h>

static uint32_t *g_seq;     // the windows it minimized, by open_seq, back to front
static int g_n, g_cap;
static uint32_t g_focus_seq;   // the one that had focus, focused again

static int index_of(uint32_t seq) {
    for (int i = 0; i < window_count; i++)
        if (windows[i]->open_seq == seq) return i;
    return -1;
}

// Any listed window on screen now?
static int any_shown(void) {
    for (int i = 0; i < window_count; i++)
        if (taskbar_lists_window(i) && windows[i]->state != WIN_MINIMIZED) return 1;
    return 0;
}

static void restore(void) {
    int focus = -1;
    for (int k = 0; k < g_n; k++) {   // back to front, so the stack comes back as it was
        int i = index_of(g_seq[k]);
        if (i < 0) continue;
        wm_window_unminimize(i);
        wm_ensure_reachable(i);   // the screen or the strip may have moved meanwhile
        if (g_seq[k] == g_focus_seq) focus = i;
    }
    g_n = 0;
    if (focus >= 0) raise_with_dialogs(focus);
}

static void show(void) {
    int f = wm_focus_index();
    g_focus_seq = f >= 0 ? windows[f]->open_seq : 0;
    g_n = 0;
    for (int i = 0; i < window_count; i++) {
        if (!taskbar_lists_window(i) || windows[i]->state == WIN_MINIMIZED) continue;
        if (g_n == g_cap) {
            int cap = g_cap ? g_cap * 2 : 16;
            uint32_t *s = realloc(g_seq, (size_t)cap * sizeof *s);
            if (!s) break;   // what was recorded still comes back
            g_seq = s;
            g_cap = cap;
        }
        g_seq[g_n++] = windows[i]->open_seq;
    }
    for (int k = 0; k < g_n; k++) {
        int i = index_of(g_seq[k]);
        if (i >= 0) wm_window_minimize(i);
    }
}

void wm_show_desktop_toggle(void) {
    if (g_n && !any_shown()) restore();
    else show();
    WM_REDRAW();
}

int wm_show_desktop_active(void) { return g_n > 0 && !any_shown(); }
