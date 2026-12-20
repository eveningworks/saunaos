// See brightness_popup.h: the sun and its wheel; the card is the shell's.
#include "wm_internal.h"
#include "brightness_popup.h"
#include "tray_slider_popup.h"
#include "wm_tray.h"

#define BRIGHTNESS_SETTING "system.brightness"
#define BRIGHTNESS_STEP 5

static struct tray_slider_popup g_popup;

// `auto` shows the sun only where there is a backlight to move, as Windows 11
// and Plasma do. The item is REGISTERED either way and hidden in its slot, so
// `always` -- how a GUI tool keeps this card covered under QEMU -- costs no
// re-registration and cannot reorder the strip.
static void apply_visibility(void) {
    tray_set_hidden(g_popup.tray_id, !tray_want_shown("brightness", g_popup.unavailable[0] == 0));
}

void brightness_tray_init(void) {
    g_popup.setting = BRIGHTNESS_SETTING;
    g_popup.step = BRIGHTNESS_STEP;
    // ON THE GENERATION, NEVER PER FRAME: tray_want_shown() reads
    // /etc/desktop.conf, and tray_slider_poll() fires this only when some
    // setting moved.
    g_popup.on_reload = apply_visibility;
    tray_slider_init(&g_popup, "tray-brightness");
    apply_visibility();
}

void brightness_poll_config(void) { tray_slider_poll(&g_popup); }
int brightness_handle_wheel(int mx, int my, int notches) { return tray_slider_wheel(&g_popup, mx, my, notches); }
int brightness_tray_hidden(void) { return tray_is_hidden(g_popup.tray_id); }
int brightness_tray_id(void) { return g_popup.tray_id; }
int brightness_level(void) { return g_popup.level; }
const char *brightness_unavailable_text(void) { return g_popup.unavailable; }
