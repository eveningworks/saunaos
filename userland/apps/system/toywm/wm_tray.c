// toywm's half of the tray: the shell's rects, and what a press on an item
// does -- see wm_tray.h. The items themselves are deskshell's tray.c.
#include "wm_tray.h"

#include "wm_internal.h"
#include "wm_cards.h"
#include "wm_conf.h"       // wm_setting_generation()
#include "wm_showdesk.h"
#include "wm_taskbar.h"     // the band, along the strip
#include "osk.h"
#include "base/usetting.h"
#include "ui/uui_primitives.h"   // uui_hit
#include "win_proto.h"
#include "kapi.h"
#include <stdio.h>
#include "kappend.h"

_Static_assert(WIN_TRAY_OSK == WIN_CARD_COUNT, "a card's item is keyed by its card");
_Static_assert(WIN_TRAY_KEYS <= 32, "the keys kept fit a mask");

static struct win_shell_rect g_rect[WIN_TRAY_KEYS];
static uint32_t g_have;   // a bit per key the last set named

// `desktop.tray.<key>` resolved against whether the hardware behind the item
// exists: `auto` asks the hardware, the other two outrank it. Unknown or unset
// reads as `auto`, which is the registry's default.
int tray_want_shown(const char *key, int hardware_present) {
    char name[SETTING_ABI_QUALIFIED_MAX];
    k_snprintf(name, sizeof name, "desktop.tray.%s", key);
    // usetting_get(), not sys_setting(): these are DECLARED settings
    // (/usr/share/settings), which the syscall alone cannot see.
    char value[SETTING_ABI_VALUE_MAX];
    if (usetting_get(name, value, sizeof value) && value[0]) {
        if (k_strcmp(value, TRAY_SHOW_ALWAYS) == 0) return 1;
        if (k_strcmp(value, TRAY_SHOW_NEVER) == 0) return 0;
    }
    return hardware_present;
}

// Read once per settings generation: Super+A asks it.
int tray_quick_grouped(void) {
    static uint32_t seen;
    static int grouped = 1, primed;
    uint32_t gen = wm_setting_generation();
    if (primed && gen == seen) return grouped;
    primed = 1;
    seen = gen;
    char v[16];
    grouped = !(usetting_get("desktop.tray.quick", v, sizeof v) && !k_strcmp(v, "off"));
    return grouped;
}

// A set replaces the last as it arrives, as the buttons' rects do (wm_shellbar.c).
void wm_tray_rect(uint32_t key, int c, const struct win_shell_rect *r) {
    if (c & WIN_RECT_FIRST) g_have = 0;
    if (key >= WIN_TRAY_KEYS) return;
    g_rect[key] = *r;
    g_have |= 1u << key;
}

void wm_tray_forget(void) { g_have = 0; }

void wm_tray_press(uint32_t key) {
    if (key > 0 && key < WIN_CARD_COUNT) wm_cards_tray((int)key);
    else if (key == WIN_TRAY_OSK) osk_toggle();
    else if (key == WIN_TRAY_SHOWDESK) wm_show_desktop_toggle();
}

int tray_key_rect(int key, int *x, int *y, int *w, int *h) {
    if (key < 0 || key >= WIN_TRAY_KEYS || !(g_have & (1u << key))) return 0;
    struct urect b;
    taskbar_band(&b);
    *x = b.x + g_rect[key].x;
    *y = b.y + g_rect[key].y;
    *w = g_rect[key].w;
    *h = g_rect[key].h;
    return 1;
}

int tray_clock_rect(int *x, int *y, int *w, int *h) { return tray_key_rect(WIN_CARD_CALENDAR, x, y, w, h); }
int tray_showdesk_rect(int *x, int *y, int *w, int *h) { return tray_key_rect(WIN_TRAY_SHOWDESK, x, y, w, h); }

int tray_card_at(int mx, int my) {
    for (int k = 1; k < WIN_CARD_COUNT; k++) {
        int x, y, w, h;
        if (tray_key_rect(k, &x, &y, &w, &h) && uui_hit(x, y, w, h, mx, my)) return k;
    }
    return 0;
}

int tray_left(void) {
    int x, y, w, h;
    if (tray_key_rect(WIN_TRAY_ALL, &x, &y, &w, &h)) return taskbar_vertical() ? y : x;
    struct urect b;
    taskbar_band(&b);
    return taskbar_vertical() ? b.y + b.h : b.x + b.w;
}

void tray_fallback_rect(int *x, int *y, int *w, int *h) {
    int end = taskbar_vertical() ? screen_h : screen_w;
    taskbar_slice_rect(end - ugfx_px(32), ugfx_px(16), x, y, w, h);
}

int wm_tray_describe(char *out, int cap) {
    struct k_text t;
    k_text_init(&t, out, cap > 0 ? (size_t)cap : 0);
    for (int k = 0; k < WIN_TRAY_KEYS; k++)
        if (g_have & (1u << k))
            k_append(&t, "%s[%d,%d,%d,%d,%d]", t.len ? "," : "", k, g_rect[k].x, g_rect[k].y, g_rect[k].w,
                     g_rect[k].h);
    return (int)t.len;
}
