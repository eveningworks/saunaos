// The desktop-entry reload, as a job on the process's worker thread
// (base/uworker.h; wm_apps_worker.h). The worker owns g_job's set and
// icons from submit to take, the main loop from the take on.
#include <string.h>
#include "wm_apps_worker.h"
#include "wm_internal.h"   // the repaint after an icon lands
#include "rt/sys.h"
#include "base/uworker.h"
#include "media/icon_cache.h"
#include "base/ulistdir.h"   // the tray's icon set
#include "wm_watch.h"        // the settings' change counter: a new menu size re-warms
#include "wm_tray.h"
#include "wm_log.h"
#include "ui/uui_menubar.h"
#include <stdlib.h>

#define SIZES_MAX 8

static struct {
    struct uworker_job job;    // first: the worker hands this pointer back
    int force;
    int sizes[SIZES_MAX];      // the icon cache's sizes when asked
    int nsizes;
    struct gui_apps_set set;
    struct icon_batch icons;   // every entry's icon at every size, decoded
    int built;                 // set holds a build (0: the directory was unchanged)
    uint32_t ms;
} g_job;

// Worker-only: the fingerprint of the directory as last built.
static uint64_t g_fp;
static int g_fp_known;

// On the worker: the build sleeps on the disk and the volume lock, which
// is the whole point of doing it here -- and so does every icon decode.
static void run_one(struct uworker_job *j) {
    (void)j;
    uint64_t t0 = sys_monotonic_ns();
    // Ask the cheap question first -- one directory listing, no file
    // reads -- before re-reading every entry.
    uint64_t fp = gui_apps_dir_fingerprint();
    g_job.built = 0;
    if (g_job.force || !g_fp_known || fp != g_fp) {
        g_fp = fp;
        g_fp_known = 1;
        g_job.built = gui_apps_build(&g_job.set) == 0;
    }
    for (int i = 0; g_job.built && i < g_job.set.count; i++) {
        const char *icon = g_job.set.entries[i].icon;
        for (int k = 0; icon && icon[0] && k < g_job.nsizes; k++)
            icon_batch_add(&g_job.icons, icon, g_job.sizes[k]);
    }
    icon_batch_decode(&g_job.icons);
    g_job.ms = (uint32_t)((sys_monotonic_ns() - t0) / 1000000u);
}

void wm_apps_reload_request(int force) {
    if (uworker_busy(&g_job.job)) return;
    g_job.force = force;
    g_job.nsizes = icon_cache_sizes(g_job.sizes, SIZES_MAX);
    g_job.job.run = run_one;
    uworker_submit(&g_job.job);
}

int wm_apps_reload_busy(void) { return uworker_busy(&g_job.job); }

int wm_apps_reload_take(struct gui_apps_set *out, struct icon_batch *icons,
                        uint32_t *build_ms) {
    if (!uworker_take(&g_job.job)) return 0;
    int built = g_job.built;
    if (built) {
        *out = g_job.set;
        *icons = g_job.icons;
    } else {
        icon_batch_free(&g_job.icons);
    }
    memset(&g_job.set, 0, sizeof g_job.set);
    memset(&g_job.icons, 0, sizeof g_job.icons);
    if (build_ms) *build_ms = g_job.ms;
    return built;
}

// ---- icons first asked for on the frame ----------------------------------
//
// icon_cache_defer() (media/icon_cache.h) is on from the first frame: a
// size or a name never decoded is queued, the frame draws its letter tile,
// and the queue is decoded here and installed a frame or two later --
// repainting everything, since the icon may be on any surface the WM draws.
static struct { struct uworker_job job; struct icon_batch b; } g_icons;

static void icons_run(struct uworker_job *j) {
    (void)j;
    icon_batch_decode(&g_icons.b);
}

static void tray_poll(void);

void wm_icons_poll(void) {
    tray_poll();
    if (uworker_take(&g_icons.job)) {
        icon_cache_install(&g_icons.b);
        wm_damage_rect(0, 0, screen_w, screen_h);
        WM_REDRAW();
    }
    if (uworker_busy(&g_icons.job) || !icon_cache_take_deferred(&g_icons.b)) return;
    g_icons.job.run = icons_run;
    uworker_submit(&g_icons.job);
}

// ---- the tray's and the menus' pictures, decoded before they are first shown
//
// A tray item changes picture with its state (connecting, a battery level),
// and a picture first shown as its placeholder flickers -- as does a
// menu's row the first time the menu opens after boot, and a menu row
// may carry any icon: a verb's (tb-*), an app's, a window's, a file
// type's. So the tray-* set is decoded on the worker at start at the
// tray's size, and EVERY other icon at a menu row's, installed whole.
static struct { struct uworker_job job; struct icon_batch b; int tray, menu; uint32_t ms; } g_tray;
static int g_warmed;
int wm_icons_warmed(void) { return g_warmed; }

static void tray_run(struct uworker_job *j) {
    (void)j;
    uint64_t t0 = sys_monotonic_ns();
    struct ulist_entry *e;
    int n = ulistdir("/usr/share/icons", &e);
    for (int i = 0; i < n; i++) {
        size_t l = strlen(e[i].name);
        if (l < 8 || strcmp(e[i].name + l - 4, ".qoi")) continue;
        int size = !strncmp(e[i].name, "tray-", 5) ? g_tray.tray : g_tray.menu;
        if (size <= 0) continue;
        e[i].name[l - 4] = '\0';
        icon_batch_add(&g_tray.b, e[i].name, size);
    }
    if (n > 0) free(e);
    icon_batch_decode(&g_tray.b);
    g_tray.ms = (uint32_t)((sys_monotonic_ns() - t0) / 1000000u);
}

int wm_icons_warm(int tray, int menu) {
    if (uworker_busy(&g_tray.job)) return 0;
    g_tray.tray = tray;
    g_tray.menu = menu;
    g_tray.job.run = tray_run;
    uworker_submit(&g_tray.job);
    return 1;
}

// A settings change that moves either size (menu spacing, the display
// scale) warms the set again at the new one; the old size's entries stay.
void wm_icons_config_poll(void) {
    static uint64_t seen;
    uint64_t gen = wm_watch_config_gen();
    if (!g_warmed || gen == seen) return;
    int tray = wm_tray_icon_size(), menu = uui_menubar_icon_px();
    if ((tray == g_tray.tray && menu == g_tray.menu) || wm_icons_warm(tray, menu)) seen = gen;
}

static void tray_poll(void) {
    if (!uworker_take(&g_tray.job)) return;
    int n = g_tray.b.n;
    icon_cache_install(&g_tray.b);
    if (!g_warmed) wm_logf("wm: %d icons warmed at %d (tray %d) in %u ms\n", n, g_tray.menu,
                           g_tray.tray, g_tray.ms);
    g_warmed = 1;
    wm_damage_rect(0, 0, screen_w, screen_h);
    WM_REDRAW();
}
