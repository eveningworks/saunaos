// An NVIDIA GM20x as a display driver: the firmware's picture as it is,
// and a change of mode on request (nvidia_mode.c). For a CRT, which shows
// a DOS game's own mode as it is: docs/design/nvidia-modeset-design.md.
//
// THE INVARIANT: nothing here writes the display engine before the first
// set_mode, and none happens at boot (`mode_not_kept`), so a restart is
// always the way back to a picture.
//
// CLAIMED IN TWO HALVES. The probe runs before any clock and only reads;
// the monitor is asked over a channel whose waits the clock bounds, so its
// EDID and the modes come at INIT_SETTLE. Without them this is vesafb.
//
// No cursor plane, no flip: the card scans its memory all the time.
#include "display.h"
#include "nvidia_display.h"
#include "nvidia_internal.h"
#include "nvidia_mode.h"
#include "nvidia_readout.h"
#include "driver.h"
#include "initcall.h"
#include "klog.h"
#include "kfmt.h"
#include "string.h"

DRIVER_DECLARE("nvidia-display", "display", "NVIDIA GTX 900 (GM20x) display engine, modes for a CRT");

static struct display_surface g_surface;

static int nvidia_probe(void) {
    extern void vesafb_get_probe_surface(struct display_surface *out);
    if (!nvidia_readout_present() || !nv_attach()) return 0;
    vesafb_get_probe_surface(&g_surface);
    return g_surface.addr && g_surface.bpp == 32 && nv_is_vram_start(g_surface.addr) &&
           nvidia_mode_scans(g_surface.width, g_surface.height, g_surface.pitch);
}

static void nvidia_get_surface(struct display_surface *out) { *out = g_surface; }

// A person's list: the firmware's size and the ladder's, none wider than
// the monitor itself lists (1280x720 is inside a 15" CRT's limits, and
// nothing it can show sharply). The VGA modes
// under 480 lines are for a program that asks (set_mode takes any size
// nvidia_mode_find() knows).
#define MODES_MAX 12
static struct display_mode g_modes[MODES_MAX];
static int g_nmodes;

static void add_mode(uint32_t w, uint32_t h) {
    struct edid_timing t;
    for (int i = 0; i < g_nmodes; i++)
        if (g_modes[i].width == w && g_modes[i].height == h) return;
    if (g_nmodes < MODES_MAX && nvidia_mode_find(w, h, 0, &t))
        g_modes[g_nmodes++] = (struct display_mode){ .width = w, .height = h, .bpp = 32 };
}

static int nvidia_mode_count(void) { return g_nmodes; }

static void nvidia_mode_at(int index, struct display_mode *out) {
    if (index < 0 || index >= g_nmodes) index = 0;
    k_memcpy(out, &g_modes[index], sizeof *out);
}

static int nvidia_set_mode(const struct display_mode *m) {
    if (!m || m->bpp != 32) return 0;
    uint32_t pitch = (m->width * 4 + 255) & ~255u;
    if (pitch < g_surface.pitch) pitch = g_surface.pitch;   // the firmware's 4096 holds 1024 pixels
    if (!nvidia_mode_set(m->width, m->height, m->hz, pitch)) return 0;
    g_surface.width = m->width;
    g_surface.height = m->height;
    g_surface.pitch = pitch;
    uint32_t mhz = nvidia_mode_refresh_mhz();
    klog_printf("nvidia: %ux%u at %u.%02u Hz\n", m->width, m->height, mhz / 1000, mhz % 1000 / 10);
    return 1;
}

static int nvidia_rate_at(uint32_t w, uint32_t h, int index) {
    struct edid_timing t;
    if (index < 0) return nvidia_mode_find(w, h, 0, &t) ? (int)((edid_refresh_mhz(&t) + 500) / 1000) : 0;
    for (int hz = 255, n = 0; hz > 0; hz--)
        if (nvidia_mode_find(w, h, (uint32_t)hz, &t) && n++ == index) return hz;
    return 0;
}

static struct display_driver nvidia_driver = {   // its caps gain MODESET at INIT_SETTLE
    .name = "nvidia-display",
    .probe = nvidia_probe,
    .get_surface = nvidia_get_surface,
    .mode_count = nvidia_mode_count,
    .mode_at = nvidia_mode_at,
    .set_mode = nvidia_set_mode,
    .mode_not_kept = 1,
    .refresh_mhz = nvidia_mode_refresh_mhz,
    .rate_at = nvidia_rate_at,
};

int nvidia_display_modes(void) { return display_active() == &nvidia_driver && display_has(DISPLAY_CAP_MODESET); }

void nvidia_display_register(void) { display_register(&nvidia_driver); }

static void nvidia_modes_init(void) {
    if (display_active() != &nvidia_driver) return;
    if (!nvidia_readout_monitor()) {
        klog_write("nvidia: no monitor answered -- the firmware's mode is the only one\n");
        return;
    }
    if (!nvidia_mode_adopt(g_surface.pitch)) {
        klog_write("nvidia: the mode on screen is no monitor's first -- it is the only one\n");
        return;
    }
    nvidia_driver.read_edid = nv_monitor_raw;
    display_reread_edid();
    int w, h;
    const struct display_edid *e = nv_monitor();
    int widest = e->timing[0].hactive;
    for (int i = 0; i < e->mode_count; i++)
        if (e->mode[i].w > widest) widest = e->mode[i].w;
    for (int i = 0; display_ladder_mode(i, &w, &h); i++)
        if (w <= widest) add_mode((uint32_t)w, (uint32_t)h);
    add_mode(g_surface.width, g_surface.height);   // the firmware's, if the ladder lacks it
    if (!g_nmodes) return;
    nvidia_driver.caps |= DISPLAY_CAP_MODESET;
    klog_printf("nvidia: %d modes inside the monitor's limits\n", g_nmodes);
}
INITCALL(nvidia_modes_init, INIT_SETTLE);
