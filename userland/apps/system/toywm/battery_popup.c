// See battery_popup.h. The tray's battery item; its card is the shell's.
#include "wm_internal.h"
#include "wm_spawn.h"   // starts programs off the frame
#include "battery_popup.h"
#include "wm_cards.h"
#include "crash_notice.h"
#include "wm_tray.h"
#include "wm_taskbar.h"     // taskbar_dark()
#include "base/upower.h"
#include "base/ulog.h"
#include "ui/utheme.h"
#include "kapi.h"
#include "rt/sys.h"
#include "wm_conf.h"   // wm_setting_generation()

static int g_tray_id = -1;
static struct upower g_p;
static uint64_t g_seen_power;       // QUERY_POWER's generation last read
static uint32_t g_seen_setting;
static int g_last_present = -1;
static int g_warned;                // the low notice went up this discharge
static char g_icon[32] = "tray-battery-100";
static uint32_t g_ink;              // the icon's own ink; 0 the panel's

// --- the facts ------------------------------------------------------------

static void choose_icon(void) {
    // An unknown charge keeps the glyph it had: an empty one reads as dead.
    if (g_p.percent < 0) { tray_set_ink(g_tray_id, g_ink = 0); return; }
    int pct = g_p.percent;
    // In tenths, but never an empty glyph while there is charge: 1-9% shows
    // a sliver, as Windows' does.
    int tenths = (pct + 5) / 10;
    if (pct > 0 && !tenths) tenths = 1;
    k_snprintf(g_icon, sizeof g_icon, g_p.charging ? "tray-battery-charging-%d" : "tray-battery-%d", tenths * 10);
    tray_set_icon(g_tray_id, g_icon);
    // Amber and red only when it is running down; a charging battery at 4%
    // is getting better, and says so with its bolt.
    uint32_t ink = 0;
    if (!g_p.charging && g_p.percent >= 0 && !g_p.plugged) {
        int dark = taskbar_dark();
        if (g_p.percent < UPOWER_CRITICAL_PCT) ink = dark ? ugfx_rgb(255, 107, 107) : ugfx_rgb(196, 43, 28);
        else if (g_p.percent < UPOWER_LOW_PCT) ink = dark ? ugfx_rgb(240, 160, 48) : ugfx_rgb(176, 88, 0);
    }
    g_ink = ink;
    tray_set_ink(g_tray_id, ink);
}

static void open_power_settings(void) {
    wm_spawn("/bin/wm/system/settings", "desktop.lid", 0, 0);
}

// THE LOW NOTICE: once each time the charge falls through UPOWER_WARN_PCT
// on battery; plugging in re-arms it.
static void low_notice(void) {
    if (g_p.plugged || g_p.charging || g_p.percent < 0) { g_warned = 0; return; }
    if (g_warned || g_p.percent > UPOWER_WARN_PCT) return;
    g_warned = 1;
    char sub[64];
    k_snprintf(sub, sizeof sub, "%d%% left. Plug in the charger.", g_p.percent);
    crash_notice_action("Battery low", sub, "cat-power", "Power settings", open_power_settings);
    ulogf("wm: battery low (%d%%) -- the notice is up\n", g_p.percent);
}

static void refresh(void) {
    if (upower_read(&g_p) != 0) {
        k_memset(&g_p, 0, sizeof g_p);
        g_p.percent = -1;
        g_p.seconds = -1;
    }
    g_seen_power = g_p.generation;
    choose_icon();
    low_notice();
}

void battery_poll(void) {
    if (upower_generation() != g_seen_power) refresh();
    // A battery with no charge to show (the ASUS's, whose EC reads nothing)
    // is not shown: a full glyph and "?" would be a claim nobody made.
    int present = g_p.batteries > 0 && g_p.percent >= 0;
    uint32_t sg = wm_setting_generation();
    if (sg != g_seen_setting || present != g_last_present) {
        g_seen_setting = sg;
        g_last_present = present;
        tray_set_hidden(g_tray_id, !tray_want_shown("battery", present));
    }
    if (wm_cards_shows() == WIN_CARD_BATTERY && tray_is_hidden(g_tray_id)) wm_cards_close();
}

void battery_tray_init(void) {
    g_tray_id = tray_register_icon(g_icon);
    refresh();
    g_warned = g_p.percent >= 0 && g_p.percent <= UPOWER_WARN_PCT;   // not news at sign-in
    g_seen_setting = wm_setting_generation();
    g_last_present = g_p.batteries > 0 && g_p.percent >= 0;
    tray_set_hidden(g_tray_id, !tray_want_shown("battery", g_last_present));
}

int battery_tray_id(void) { return g_tray_id; }
int battery_tray_hidden(void) { return tray_is_hidden(g_tray_id); }
void battery_summary(char *out, unsigned cap) { upower_summary(&g_p, out, cap); }
const char *battery_icon(void) { return g_icon; }

void battery_debug(struct battery_debug *d) {
    d->batteries = g_p.batteries;
    d->percent = g_p.percent;
    d->charging = g_p.charging;
    d->discharging = g_p.discharging;
    d->plugged = g_p.plugged;
    d->seconds = g_p.seconds;
    d->warned = g_warned;
    d->ink = g_ink;
}
