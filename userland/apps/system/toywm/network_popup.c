// See network_popup.h. The tray's network icon over net/unetview.h; the
// card is the desktop shell's.
#include "wm_internal.h"
#include "network_popup.h"
#include "wm_tray.h"
#include "wm_conf.h"   // wm_setting_generation()
#include "wm_login.h"  // wm_login_damage()
#include "ui/utheme.h"
#include "kapi.h"

static int g_tray_id = -1;
static const char *g_icon = "tray-network-off";
static struct unetview g_view;
static struct unetview_watch g_watch;
static uint32_t g_seen_generation;
// THE CARD SHOWN STAYS SHOWN WHEN IT IS SWITCHED OFF, here as in the shell's
// card: pinned while it is up, so the read keeps it once it goes down
// (unetview_read() lets go of a pin that is up again, or gone).
static char g_pin[NET_ABI_NAME_MAX];

// CONNECTING: the limited glyph's links drawing in, then held -- the change
// it is waiting for, drawn as it happens. Frame 0 and the last three ARE the
// limited and connected icons; gen_icons.py draws the four between and the
// dotted still.
static const char *const CONNECTING_FRAMES[] = {
    "tray-network-limited", "tray-network-connecting-1", "tray-network-connecting-2",
    "tray-network-connecting-3", "tray-network-connecting-4",
    "tray-network", "tray-network", "tray-network",
};
static const struct tray_anim CONNECTING = {
    CONNECTING_FRAMES, sizeof CONNECTING_FRAMES / sizeof CONNECTING_FRAMES[0], 150,
    "tray-network-connecting",
};

// TWO CLOCKS: the device on a once-a-second cadence (a memcpy out of a live
// kernel table), visibility on the SETTINGS GENERATION, because
// tray_want_shown() reads /etc/desktop.conf.
void network_poll(void) {
    struct unetview now;
    if (g_view.have_device && !g_view.admin_down) k_strlcpy(g_pin, g_view.name, sizeof g_pin);
    unetview_read(&g_watch, &now, 0, g_pin, sizeof g_pin);
    int changed = now.have_device != g_view.have_device || now.connected != g_view.connected ||
                  now.link_local != g_view.link_local || now.link_up != g_view.link_up ||
                  now.link_known != g_view.link_known || now.admin_down != g_view.admin_down ||
                  now.device_count != g_view.device_count || now.asking != g_view.asking ||
                  now.connecting != g_view.connecting || now.cable_out != g_view.cable_out ||
                  now.negotiating != g_view.negotiating || k_strcmp(now.ip, g_view.ip) != 0 ||
                  k_strcmp(now.name, g_view.name) != 0;
    g_view = now;
    uint32_t gen = wm_setting_generation();
    if (gen != g_seen_generation || changed) {
        g_seen_generation = gen;
        tray_set_hidden(g_tray_id, !tray_want_shown("network", g_view.have_device));
    }
    if (changed) {
        g_icon = unetview_icon(&g_view);
        tray_set_icon(g_tray_id, g_icon);
        if (g_view.connecting) tray_set_anim(g_tray_id, &CONNECTING);
        wm_login_damage();   // its network button and card say the same
    }
}

void network_view(struct unetview *v) { *v = g_view; }
int network_tray_hidden(void) { return tray_is_hidden(g_tray_id); }
int network_tray_id(void) { return g_tray_id; }

void network_tray_init(void) {
    unetview_read(&g_watch, &g_view, 0, 0, 0);
    g_icon = unetview_icon(&g_view);
    g_tray_id = tray_register_icon(g_icon);
    tray_set_hidden(g_tray_id, !tray_want_shown("network", g_view.have_device));
}

void network_headline(char *title, unsigned tcap, char *sub, unsigned scap, uint32_t *badge) {
    int k = unetview_headline(&g_view, g_view.admin_down, title, tcap, sub, scap);
    if (badge)
        *badge = k == UNETVIEW_OK ? UTHEME_ACCENT
               : k == UNETVIEW_WARN ? utheme_severity(UTHEME_SEV_WARNING)
                                    : ugfx_blend(utheme_current()->text_muted, UTHEME_WHITE, 80);
}

const char *network_icon(void) {
    if (!g_view.connecting) return unetview_icon(&g_view);
    return g_tray_id >= 0 ? tray_icon_now(g_tray_id) : CONNECTING.still;
}
