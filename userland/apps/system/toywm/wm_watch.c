// Pushed configuration for the compositor -- see wm_watch.h.
#include "wm_watch.h"
#include "wm_log.h"
#include "wm_conf.h"   // wm_setting_generation(), defined here
#include "wm_internal.h"   // wm_render_reset()
#include <stdio.h>
#include <string.h>
#include "rt/sys.h"
#include "base/usetting.h"   // usetting_kernel_prefetch()
#include "base/udclick.h"
#include "ui/utheme.h"
#include "ui/utheme_file.h"   // utheme_path(), warmed on the worker
#include "base/udirs.h"
#include "base/uconf.h"
#include "base/uworker.h"
#include "setting_abi.h"   // SETTING_OP_COUNT
#include "base/uchange.h"   // uchange_settings()
#include "base/utrash.h"
#include "base/udatadir.h"
#include "base/urecent.h"

static const char *PATH[WM_TOPIC_COUNT] = {
    [WM_TOPIC_SETTINGS] = 0,                    // an event, not a path
    [WM_TOPIC_ETC]      = "/etc",
    [WM_TOPIC_APPS]     = "/usr/wm/applications",
    [WM_TOPIC_DESKTOP]  = 0,                    // the known folder, set below
    [WM_TOPIC_EFFECTS]  = "/etc/effects",
    [WM_TOPIC_TRASH]    = 0,                    // in the home, set below
    [WM_TOPIC_THUMBS]   = 0,                    // the person's cache, set below
    [WM_TOPIC_USER_CONF] = 0,                   // $XDG_CONFIG_HOME, set below
    [WM_TOPIC_USER_EFFECTS] = 0,
};

static int g_id[WM_TOPIC_COUNT];         // the kernel's watch id, > 0
static uint64_t g_gen[WM_TOPIC_COUNT];   // moved by the events, at once

// WHAT THE POLLERS SEE LAGS THE EVENTS BY ONE REFRESH. A change moves
// g_gen at once; the worker then re-reads every config file the cache
// holds (uconf_cache_refresh()), and only then are the sampled counters
// published -- so the pollers' re-reads, all on this thread, are answered
// from memory instead of each waiting out the disk and the volume lock.
// dconf's shape: a change costs the reader nothing but a memory read.
static uint64_t g_pub[WM_TOPIC_COUNT], g_want[WM_TOPIC_COUNT];
static uint32_t g_kgen_pub, g_kgen_want;   // the settings registry's own generation
static struct uworker_job g_refresh;
static int g_refreshed;                    // files the last refresh read
static unsigned long g_refreshes;
static int g_primed;

static uint64_t raw_gen(enum wm_topic t) {
    if (PATH[t] && g_id[t] <= 0) return sys_fs_generation();   // the fallback
    return g_gen[t];
}

static uint32_t raw_kgen(void) {
    uint32_t g = uchange_settings();   // the clock page's copy, once a frame for free
    if (g) return g;
    struct setting_msg msg;
    memset(&msg, 0, sizeof msg);
    msg.op = SETTING_OP_COUNT;   // any op fills `generation`; COUNT has no arguments
    return sys_setting(&msg) == 0 ? msg.generation : 0;
}

static void refresh_run(struct uworker_job *j) {
    (void)j;
    // uconf only: usetting_schema's own state is unlocked, this thread's.
    g_refreshed = uconf_cache_refresh();
    usetting_kernel_prefetch();   // the kernel's values too: a getter may read a file
    // ...and the theme the settings name, found through the cache here
    // (utheme_path() looks in three folders), so the publish's theme reload
    // on the frame reads nothing. desktop.theme's own file is read here
    // directly: usetting is the frame's.
    char stem[SETTING_ABI_VALUE_MAX] = "", path[UTHEME_PATH_MAX];
    if (!uconf_get_layered("/etc/desktop.conf", "theme", stem, sizeof stem) || !stem[0])
        k_strlcpy(stem, "light", sizeof stem);   // the declaration's Default=
    utheme_path(stem, path, sizeof path);
}

void wm_watch_init(void) {
    uconf_count_thread();   // `gui frameio` counts this thread's reads: the frame's
    // The personal folders before anything lists them (base/udirs.h).
    udir_create_all();
    PATH[WM_TOPIC_DESKTOP] = udir_path(UDIR_DESKTOP);
    // The bin and the thumbnail cache are made on first use, and a watch
    // needs a folder to watch: one refused falls back to EVERY write.
    static char bin_files[288], bin_info[288];
    snprintf(bin_files, sizeof bin_files, "%s/files", utrash_home_bin());
    snprintf(bin_info, sizeof bin_info, "%s/info", utrash_home_bin());
    sys_mkdir(utrash_home_bin());
    sys_mkdir(bin_files);
    sys_mkdir(bin_info);
    PATH[WM_TOPIC_TRASH] = bin_files;
    // The person's cache and config folders (users stage D1c).
    char *thumbs = udatadir_cache_prepare("thumbnails", "/var/cache/thumbnails");
    if (thumbs) sys_mkdir(thumbs);
    PATH[WM_TOPIC_THUMBS] = thumbs;   // kept for the process's life
    PATH[WM_TOPIC_RECENT] = urecent_dir();   // made by naming it
    static char user_conf[UCONF_USER_PATH_MAX], user_effects[UCONF_USER_PATH_MAX];
    if (uconf_user_path("/etc/effects", user_effects, sizeof user_effects) == 1 &&
        uconf_user_dir_ensure()) {
        sys_mkdir(user_effects);
        snprintf(user_conf, sizeof user_conf, "%s", user_effects);
        *strrchr(user_conf, '/') = 0;
        PATH[WM_TOPIC_USER_CONF] = user_conf;
        PATH[WM_TOPIC_USER_EFFECTS] = user_effects;
    }
    for (int t = 0; t < WM_TOPIC_COUNT; t++) {
        g_gen[t] = 1;
        if (!PATH[t]) continue;
        g_id[t] = sys_fs_watch(PATH[t]);
        if (g_id[t] <= 0)
            wm_logf("wm: no watch on %s (%d) -- polling it instead\n", PATH[t], g_id[t]);
    }
}

void wm_watch_fired(int id) {
    // SEVERAL TOPICS CAN SHARE AN ID: the kernel hands back the same id
    // for the same path, and matches by hash, so bump every topic on it.
    // WIN_FSWATCH_OVERFLOW: more fired than the kernel's queue named --
    // every watched topic re-reads.
    for (int t = 0; t < WM_TOPIC_COUNT; t++)
        if (g_id[t] > 0 && (g_id[t] == id || id == WIN_FSWATCH_OVERFLOW)) g_gen[t]++;
}

void wm_watch_setting(void) { g_gen[WM_TOPIC_SETTINGS]++; }

// On the publish of a settings change, with the cache refreshed.
static void settings_published(void) {
    udclick_reload();   // the compositor's own clicks: title bars, desktop icons
    // Its corners and scrollbars, and the theme (ui/utheme.h). A theme
    // that changed repaints everything: every frame and the taskbar are
    // drawn from it, and a damage-limited frame would leave the rest in
    // the old colours -- the font change's reason for wm_render_reset().
    struct utheme before = *utheme_current();
    struct wm_chrome_size chrome = wm_chrome_size();
    utheme_settings_reload();
    if (memcmp(&before, utheme_current(), sizeof before)) wm_render_reset();
    wm_chrome_changed(chrome);
}

const char *wm_watch_path(enum wm_topic t) { return (unsigned)t < WM_TOPIC_COUNT ? PATH[t] : 0; }

// A topic its reader re-reads itself, off the frame: no refresh is owed.
static int direct(int t) { return t == WM_TOPIC_RECENT; }

static uint64_t one_gen(enum wm_topic t) { return g_primed && !direct(t) ? g_pub[t] : raw_gen(t); }

uint64_t wm_watch_gen(enum wm_topic t) {
    if (t < 0 || t >= WM_TOPIC_COUNT) return 0;
    if (t == WM_TOPIC_ETC) return one_gen(t) + one_gen(WM_TOPIC_USER_CONF);
    if (t == WM_TOPIC_EFFECTS) return one_gen(t) + one_gen(WM_TOPIC_USER_EFFECTS);
    return one_gen(t);
}

uint32_t wm_setting_generation(void) { return g_primed ? g_kgen_pub : raw_kgen(); }

void wm_watch_poll(void) {
    if (!g_primed) {
        g_primed = 1;
        for (int t = 0; t < WM_TOPIC_COUNT; t++) g_pub[t] = raw_gen(t);
        g_kgen_pub = raw_kgen();
        return;
    }
    if (uworker_take(&g_refresh)) {
        int settings = g_want[WM_TOPIC_SETTINGS] != g_pub[WM_TOPIC_SETTINGS];
        for (int t = 0; t < WM_TOPIC_COUNT; t++) g_pub[t] = g_want[t];
        g_kgen_pub = g_kgen_want;
        g_refreshes++;
        if (settings) settings_published();
    }
    if (uworker_busy(&g_refresh)) return;
    int moved = 0;
    for (int t = 0; t < WM_TOPIC_COUNT; t++)
        if (!direct(t)) moved |= (g_want[t] = raw_gen(t)) != g_pub[t];
    g_kgen_want = raw_kgen();
    moved |= g_kgen_want != g_kgen_pub;
    if (!moved) return;
    g_refresh.run = refresh_run;
    uworker_submit(&g_refresh);
}

int wm_watch_settled(void) {
    if (!g_primed || uworker_busy(&g_refresh) || raw_kgen() != g_kgen_pub) return 0;
    // A topic polled through the fallback counter moves on every write
    // anywhere, so it would never settle; the registry's TOUCH covers a
    // setting written to its file all the same.
    for (int t = 0; t < WM_TOPIC_COUNT; t++)
        if (!direct(t) && !(PATH[t] && g_id[t] <= 0) && raw_gen(t) != g_pub[t]) return 0;
    return 1;
}

void wm_watch_refresh_stats(unsigned long *refreshes, int *last_read) {
    *refreshes = g_refreshes;
    *last_read = g_refreshed;
}
