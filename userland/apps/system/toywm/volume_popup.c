// See volume_popup.h: the speaker icon and its wheel; the card is the shell's.
#include "wm_internal.h"
#include "volume_popup.h"
#include "tray_slider_popup.h"
#include "wm_tray.h"

#define VOLUME_SETTING "system.volume"
// One wheel notch. Five is what KDE, GNOME and Windows all move per notch.
#define VOLUME_STEP 5

static struct tray_slider_popup g_popup;
static const char *g_tray_icon;

static const char *icon_for(int level) {
    if (level <= 0) return "tray-volume-muted";
    if (level < 50) return "tray-volume-low";
    return "tray-volume-high";
}

void volume_tray_update(void) {
    if (g_popup.tray_id < 0) return;
    const char *want = icon_for(g_popup.level);
    if (want == g_tray_icon) return;
    g_tray_icon = want;
    tray_set_icon(g_popup.tray_id, want);
}

void volume_tray_init(void) {
    g_popup.setting = VOLUME_SETTING;
    g_popup.step = VOLUME_STEP;
    g_popup.on_level = volume_tray_update;
    g_tray_icon = icon_for(100);
    tray_slider_init(&g_popup, g_tray_icon);
    volume_tray_update();   // the registered icon follows the level read
}

void volume_poll_config(void) { tray_slider_poll(&g_popup); }
int volume_handle_wheel(int mx, int my, int notches) { return tray_slider_wheel(&g_popup, mx, my, notches); }
int volume_tray_id(void) { return g_popup.tray_id; }
int volume_level(void) { return g_popup.level; }
