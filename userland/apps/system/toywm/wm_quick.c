// Quick Settings' button -- see wm_quick.h.
#include "wm_quick.h"
#include "wm_internal.h"
#include "wm_tray.h"
#include "wm_cards.h"
#include "network_popup.h"
#include "volume_popup.h"
#include "brightness_popup.h"
#include "battery_popup.h"
#include "layout_popup.h"
#include "osk.h"
#include "wm_conf.h"   // wm_setting_generation()
#include "base/usetting.h"
#include "kapi.h"

#define SET_QUICK "desktop.tray.quick"   // off: the members are their own icons again

static int g_tray = -1;
static int g_grouped = 1;
static uint32_t g_seen_gen;

static int want_grouped(void) {
    char v[16];
    return !(usetting_get(SET_QUICK, v, sizeof v) && !k_strcmp(v, "off"));
}

int wm_quick_tray_id(void) { return g_grouped ? g_tray : -1; }
int wm_quick_grouped(void) { return g_grouped && g_tray >= 0; }

void wm_quick_poll(void) {
    uint32_t gen = wm_setting_generation();
    if (gen == g_seen_gen) return;
    g_seen_gen = gen;
    int want = want_grouped();
    if (want == g_grouped) return;
    g_grouped = want;
    if (!want && wm_cards_asked() == WIN_CARD_QUICK) wm_cards_close();
    tray_group_set(g_tray, want);
}

void wm_quick_init(void) {
    int shown[4], n = 0, silent[2], ns = 0;
    shown[n++] = network_tray_id();
    shown[n++] = volume_tray_id();
    shown[n++] = brightness_tray_id();
    shown[n++] = battery_tray_id();   // last, as Windows 11's cluster ends on it
    silent[ns++] = layout_tray_id();
    silent[ns++] = osk_tray_id();
    g_tray = tray_register_group(shown, n, silent, ns);
    g_seen_gen = wm_setting_generation();
    g_grouped = want_grouped();
    if (!g_grouped) tray_group_set(g_tray, 0);
}
