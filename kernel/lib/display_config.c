// The backlight brightness as a registered setting -- sound_config.c's
// shape: this file maps a percent to display_backlight_set() and the
// registry provides the range, the System Settings row, the tray
// flyout's value and `config set brightness` for free.
//
// Registered whether or not the display has a backlight: the SETTING is
// the user's stated preference, and a boot on a machine without the
// hardware must not discard it. `unavailable()` is the sentence a
// client shows instead of a slider there.
//
// THE FLOOR IS NOT ZERO. A duty of 0 turns the backlight off, and a
// persisted 0 would come back on every boot as a black screen the user
// cannot see to fix. Panel off is a separate, unpersisted action.
#include "display_config.h"
#include "display.h"
#include "etc_config.h"
#include "setting.h"
#include "kfmt.h"
#include "knum.h"
#include "klog.h"
#include "initcall.h"
#include "screen.h"
#include "gfx.h"
#include "string.h"

#define DISPLAY_CONFIG_FILE "/etc/saunaos.conf"
#define BRIGHTNESS_KEY "brightness"

#define BRIGHTNESS_MIN     5
#define BRIGHTNESS_MAX     100
#define BRIGHTNESS_STEP    5
#define BRIGHTNESS_DEFAULT 100

static int g_brightness = BRIGHTNESS_DEFAULT;

static int parse_pct(const char *value) {
    uint32_t v;
    if (!k_parse_u32(value, &v) || v > BRIGHTNESS_MAX) return -1;
    return (int)v;
}

static void resolution_init(void);
static void scaling_init(void);

void display_config_init(void) {
    char buf[16];
    if (etc_config_get(DISPLAY_CONFIG_FILE, BRIGHTNESS_KEY, buf, sizeof buf)) {
        int pct = parse_pct(buf);
        if (pct >= BRIGHTNESS_MIN && pct <= BRIGHTNESS_MAX) g_brightness = pct;
    }
    // The display driver claimed long before /etc was readable; only a
    // value somebody stored is pushed at the hardware, so a fresh
    // machine keeps the brightness its firmware chose.
    if (display_has(DISPLAY_CAP_BACKLIGHT) && g_brightness != BRIGHTNESS_DEFAULT)
        display_backlight_set(g_brightness);
    scaling_init();
    resolution_init();
}
INITCALL(display_config_init, INIT_CONFIG);

static void brightness_get(char *out, uint32_t out_size) {
    // The hardware's own reading when there is one, so a value set by
    // anything else (firmware, a hotkey) reports truthfully.
    int hw = display_backlight_get();
    k_snprintf(out, out_size, "%d", hw >= 0 ? hw : g_brightness);
}

static int brightness_apply(const char *value) {
    int pct = parse_pct(value);
    if (pct < BRIGHTNESS_MIN || pct > BRIGHTNESS_MAX) return SETTING_INVALID;
    g_brightness = pct;
    display_backlight_set(pct);
    char buf[16];
    k_snprintf(buf, sizeof buf, "%d", pct);
    return etc_config_set(DISPLAY_CONFIG_FILE, BRIGHTNESS_KEY, buf)
               ? SETTING_SAVED : SETTING_UNSAVED;
}

static const char *brightness_unavailable(void) {
    return display_has(DISPLAY_CAP_BACKLIGHT)
               ? 0 : "This display has no backlight control";
}

static const struct setting g_brightness_setting = {
    .who = SETTING_WHO_SEAT,
    .name   = BRIGHTNESS_KEY,
    .label  = "Brightness",
    .type   = SETTING_TYPE_INT,
    .file   = DISPLAY_CONFIG_FILE,
    .category = "Display",
    .group  = "Screen",   // one Display page, as Windows' Settings has it
    .min    = BRIGHTNESS_MIN,
    .max    = BRIGHTNESS_MAX,
    .step   = BRIGHTNESS_STEP,
    .unit   = "%",
    .get    = brightness_get,
    .apply  = brightness_apply,
    .unavailable = brightness_unavailable,
};

// --- the resolution ---------------------------------------------------
//
// An ENUM whose choices are the active driver's mode list, so System
// Settings offers only modes the adapter will show. Stored as "WxH";
// applied at boot from /etc before init starts the desktop, and live
// through screen_set_mode() otherwise.
#define RESOLUTION_KEY "resolution"

static int parse_mode(const char *s, uint32_t *w, uint32_t *h) {
    uint32_t a = 0, b = 0;
    const char *p = s;
    if (!p || !k_isdigit(*p)) return 0;
    while (k_isdigit(*p)) a = a * 10 + (uint32_t)(*p++ - '0');
    if (*p != 'x' && *p != 'X') return 0;
    p++;
    if (!k_isdigit(*p)) return 0;
    while (k_isdigit(*p)) b = b * 10 + (uint32_t)(*p++ - '0');
    if (*p || !a || !b) return 0;
    *w = a; *h = b;
    return 1;
}

static int resolution_choice(int index, char *out, uint32_t out_size) {
    int n = display_mode_count();
    if (n == 0) {   // a fixed-mode display lists exactly its own
        if (index != 0) return 0;
        k_snprintf(out, out_size, "%dx%d", gfx_width(), gfx_height());
        return 1;
    }
    if (index < 0 || index >= n) return 0;
    struct display_mode m;
    display_mode_at(index, &m);
    k_snprintf(out, out_size, "%ux%u", m.width, m.height);
    return 1;
}

static void resolution_get(char *out, uint32_t out_size) {
    k_snprintf(out, out_size, "%dx%d", gfx_width(), gfx_height());
}

// "1024x768@60": a size with one of its rates, so that both change at once --
// a CRT goes dark at each change. `hz` 0 without the rate.
static int parse_mode_rate(const char *s, uint32_t *w, uint32_t *h, uint32_t *hz) {
    char size[24];
    const char *at = s ? k_strchr(s, '@') : 0;
    *hz = 0;
    if (!at) return parse_mode(s, w, h);
    if ((size_t)(at - s) >= sizeof size || !k_parse_u32(at + 1, hz) || !*hz) return 0;
    k_strlcpy(size, s, (uint32_t)(at - s) + 1);
    return parse_mode(size, w, h);
}

static int resolution_also(const char *value) {
    uint32_t w, h, hz;
    if (!parse_mode_rate(value, &w, &h, &hz) || !hz || !screen_mode_listed(w, h)) return 0;
    for (int i = 0, r; (r = display_rate_at(w, h, i)); i++)
        if ((uint32_t)r == hz) return 1;
    return 0;
}

static int resolution_apply(const char *value) {
    uint32_t w, h, hz;
    if (!parse_mode_rate(value, &w, &h, &hz)) return SETTING_INVALID;
    if (!(hz ? screen_set_mode_at(w, h, hz) : screen_set_mode(w, h))) return SETTING_INVALID;
    if (display_active()->mode_not_kept) return SETTING_UNSAVED;
    char buf[24];
    k_snprintf(buf, sizeof buf, "%ux%u", w, h);
    return etc_config_set(DISPLAY_CONFIG_FILE, RESOLUTION_KEY, buf)
               ? SETTING_SAVED : SETTING_UNSAVED;
}

static const char *resolution_unavailable(void) {
    return display_has(DISPLAY_CAP_MODESET)
               ? 0 : "This display cannot change mode after boot";
}

static const struct setting g_resolution_setting = {
    .who = SETTING_WHO_SEAT,
    .name   = RESOLUTION_KEY,
    .label  = "Resolution",
    .type   = SETTING_TYPE_ENUM,
    .file   = DISPLAY_CONFIG_FILE,
    .category = "Display",
    .group  = "Screen",
    .choice = resolution_choice,
    .also   = resolution_also,
    .get    = resolution_get,
    .apply  = resolution_apply,
    .unavailable = resolution_unavailable,
};

// At boot: a stored mode is applied before the desktop exists, so it is
// a console re-grid and nothing more. One the driver refuses is logged
// and the boot mode kept.
static void resolution_init(void) {
    char buf[24];
    if (!etc_config_get(DISPLAY_CONFIG_FILE, RESOLUTION_KEY, buf, sizeof buf)) return;
    uint32_t w, h;
    if (!parse_mode(buf, &w, &h)) return;
    if (display_active() && display_active()->mode_not_kept) {
        klog_printf("display: stored resolution %ux%u left alone -- this driver starts in the firmware's mode\n", w, h);
        return;
    }
    if (!screen_set_mode(w, h))
        klog_printf("display: stored resolution %ux%u not applied\n", w, h);
}

// --- the refresh rate -------------------------------------------------
//
// The rates the driver has for the size ON SCREEN, so the list changes with
// the resolution. NEVER STORED: a rate belongs to its size, and the one
// driver with a choice keeps no mode over a restart (`mode_not_kept`).
#define REFRESH_KEY "refresh_rate"

static int rate_here(int index) { return display_rate_at((uint32_t)gfx_width(), (uint32_t)gfx_height(), index); }

static int refresh_now(void) { return display_rate_name(display_refresh_mhz(), rate_here); }

static int refresh_choice(int index, char *out, uint32_t out_size) {
    int hz = rate_here(index);
    if (!hz && index == 0) hz = refresh_now();   // no choice: the one there is, 0 for unknown
    else if (!hz) return 0;
    k_snprintf(out, out_size, "%d", hz);
    return 1;
}

static int refresh_label(int index, char *out, uint32_t out_size) {
    char hz[8];
    if (!refresh_choice(index, hz, sizeof hz)) return 0;
    if (hz[0] == '0') k_strlcpy(out, "Not known", out_size);
    else k_snprintf(out, out_size, "%s Hz", hz);
    return 1;
}

static void refresh_get(char *out, uint32_t out_size) { k_snprintf(out, out_size, "%d", refresh_now()); }

static int refresh_apply(const char *value) {
    uint32_t hz;
    if (!k_parse_u32(value, &hz) || !hz) return SETTING_INVALID;
    if ((int)hz != refresh_now() && !screen_set_mode_at((uint32_t)gfx_width(), (uint32_t)gfx_height(), hz))
        return SETTING_INVALID;
    return SETTING_UNSAVED;
}

static const char *refresh_unavailable(void) {
    return rate_here(1) ? 0 : "This display has one refresh rate for its size";
}

static const struct setting g_refresh_setting = {
    .who = SETTING_WHO_SEAT,
    .name   = REFRESH_KEY,
    .label  = "Refresh rate",
    .type   = SETTING_TYPE_ENUM,
    .file   = DISPLAY_CONFIG_FILE,
    .category = "Display",
    .group  = "Screen",
    .choice = refresh_choice,
    .choice_label = refresh_label,
    .get    = refresh_get,
    .apply  = refresh_apply,
    .unavailable = refresh_unavailable,
};

// --- the scaling policy ------------------------------------------------
//
// How a mode smaller than the panel lands on it. Registered on every
// machine so the row exists with its sentence; stored as a word, read
// back from the display layer, applied through display_set_scaling().
#define SCALING_KEY "scaling"

static const char *const SCALING_WORDS[] = { "aspect", "full", "center" };

static int scaling_parse(const char *s) {
    for (int i = 0; i < 3; i++)
        if (k_strcmp(s, SCALING_WORDS[i]) == 0) return i;
    return -1;
}

static int scaling_choice(int index, char *out, uint32_t out_size) {
    if (index < 0 || index > 2) return 0;
    k_strlcpy(out, SCALING_WORDS[index], out_size);
    return 1;
}

static void scaling_get(char *out, uint32_t out_size) {
    k_strlcpy(out, SCALING_WORDS[display_scaling()], out_size);
}

static int scaling_apply(const char *value) {
    int mode = scaling_parse(value);
    if (mode < 0 || !display_set_scaling(mode)) return SETTING_INVALID;
    return etc_config_set(DISPLAY_CONFIG_FILE, SCALING_KEY, SCALING_WORDS[mode])
               ? SETTING_SAVED : SETTING_UNSAVED;
}

static const char *scaling_unavailable(void) {
    return display_has(DISPLAY_CAP_SCALING)
               ? 0 : "This display has no scaler -- every mode is shown at its own size";
}

// THE SEAT'S, as the resolution is: how the screen shows a mode, which
// Windows keeps per display in the driver, not per person (users D3c).
static const struct setting g_scaling_setting = {
    .who = SETTING_WHO_SEAT,
    .name   = SCALING_KEY,
    .label  = "Scaling",
    .type   = SETTING_TYPE_ENUM,
    .file   = DISPLAY_CONFIG_FILE,
    .category = "Display",
    .group  = "Screen",
    .choice = scaling_choice,
    .get    = scaling_get,
    .apply  = scaling_apply,
    .unavailable = scaling_unavailable,
};

// Stored before the resolution is applied, so the boot-time set_mode
// places the mode the way the user chose.
static void scaling_init(void) {
    char buf[16];
    if (!etc_config_get(DISPLAY_CONFIG_FILE, SCALING_KEY, buf, sizeof buf)) return;
    int mode = scaling_parse(buf);
    if (mode >= 0) display_set_scaling(mode);
}

void display_config_setting_register(void) {
    setting_register(&g_brightness_setting);
    setting_register(&g_resolution_setting);
    setting_register(&g_refresh_setting);
    setting_register(&g_scaling_setting);
}
