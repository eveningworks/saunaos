// See network_popup.h. The network's state over net/unetview.h, for the
// sign-in screen and `gui network`; the icon and the card are the shell's.
#include "wm_internal.h"
#include "network_popup.h"
#include "wm_tray.h"
#include "wm_login.h"  // wm_login_damage()
#include "ui/utheme.h"
#include "kapi.h"

static struct unetview g_view;
static struct unetview_watch g_watch;
// THE CARD SHOWN STAYS SHOWN WHEN IT IS SWITCHED OFF, here as in the shell's
// card: pinned while it is up, so the read keeps it once it goes down
// (unetview_read() lets go of a pin that is up again, or gone).
static char g_pin[NET_ABI_NAME_MAX];

// A CADENCE, once a second: there is no netdev generation in the ABI, and the
// read is a memcpy out of a live kernel table.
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
    if (changed) wm_login_damage();   // its network button and card say the same
}

void network_view(struct unetview *v) { *v = g_view; }

int network_tray_hidden(void) {
    int x, y, w, h;
    return !tray_key_rect(WIN_CARD_NETWORK, &x, &y, &w, &h);
}

void network_headline(char *title, unsigned tcap, char *sub, unsigned scap, uint32_t *badge) {
    int k = unetview_headline(&g_view, g_view.admin_down, title, tcap, sub, scap);
    if (badge)
        *badge = k == UNETVIEW_OK ? UTHEME_ACCENT
               : k == UNETVIEW_WARN ? utheme_severity(UTHEME_SEV_WARNING)
                                    : ugfx_blend(utheme_current()->text_muted, UTHEME_WHITE, 80);
}

// The sign-in screen's: still while connecting -- the screen is not redrawn
// for the tray's frames, which are the shell's.
const char *network_icon(void) { return g_view.connecting ? "tray-network-connecting" : unetview_icon(&g_view); }
