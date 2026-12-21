// See battery_popup.h. The battery's low notice; its icon and card are the shell's.
#include "wm_internal.h"
#include "wm_spawn.h"   // starts programs off the frame
#include "battery_popup.h"
#include "crash_notice.h"
#include "wm_tray.h"
#include "base/upower.h"
#include "base/ulog.h"
#include "kapi.h"
#include "rt/sys.h"

static struct upower g_p;
static uint64_t g_seen_power;       // QUERY_POWER's generation last read
static int g_warned;                // the low notice went up this discharge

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
    low_notice();
}

void battery_poll(void) {
    if (upower_generation() != g_seen_power) refresh();
}

void battery_init(void) {
    refresh();
    g_warned = g_p.percent >= 0 && g_p.percent <= UPOWER_WARN_PCT;   // not news at sign-in
}

int battery_tray_hidden(void) {
    int x, y, w, h;
    return !tray_key_rect(WIN_CARD_BATTERY, &x, &y, &w, &h);
}
void battery_summary(char *out, unsigned cap) { upower_summary(&g_p, out, cap); }

void battery_debug(struct battery_debug *d) {
    d->batteries = g_p.batteries;
    d->percent = g_p.percent;
    d->charging = g_p.charging;
    d->discharging = g_p.discharging;
    d->plugged = g_p.plugged;
    d->seconds = g_p.seconds;
    d->warned = g_warned;
}
