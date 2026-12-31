// The display-driver registry and probe. See display.h for the design.
#include "display.h"
#include "klog.h"
#include "kfmt.h"
#include "paging.h"
#include "pci.h"
#include "pci_driver.h"   // pci_device_claim -- the card is the active driver's
#include "pci_internal.h" // pci_device_index, pci_bar_mem_addr
#include "multiboot.h" // multiboot_cmdline() -- the video= flag
#include "string.h"    // k_strstr, k_isdigit
#include "driver.h" // driver_bound() -- which driver owns the screen
#include "edid.h"
#include "gfx.h"     // gfx_back_buffer_bytes() -- the Graphics row
#include "kmutex.h"
#include "panic.h"   // panic_owned_here()
#include "kappend.h"

// driver-none: the display class registry itself

// Small and fixed: there are two drivers today and a handful is the
// realistic ceiling. A linked list would need each driver to carry a
// mutable `next`, which would stop them being `const`.
#define MAX_DISPLAY_DRIVERS 8

static const struct display_driver *g_drivers[MAX_DISPLAY_DRIVERS];
static int g_count;
static const struct display_driver *g_active;

// Which mechanism (if any) made the framebuffer write-combining. Kept
// because the three outcomes differ by orders of magnitude in speed and
// nothing on screen distinguishes them -- `gfxbench` reports it beside
// the timings so a slow result can be read rather than guessed at.
static int g_wc = PAGING_WC_NONE;

void display_register(const struct display_driver *drv) {
    // Registration is not driving: every display driver in the build
    // registers, and display_init() picks one. The bind is recorded
    // where g_active is set, below.
    if (!drv || g_count >= MAX_DISPLAY_DRIVERS) return;
    g_drivers[g_count++] = drv;
}

// A driver that advertises a capability without providing the function
// is refused outright rather than half-used. The failure it prevents is
// specifically nasty: a card needing NEEDS_FLUSH but with no flush()
// renders perfectly into memory and shows a frozen screen, which reads
// as a rendering bug anywhere but here (it did -- see the git history).
static int caps_are_honest(const struct display_driver *d) {
    if (!d->get_surface || !d->probe || !d->name) return 0;
    if ((d->caps & DISPLAY_CAP_NEEDS_FLUSH) && !d->flush) return 0;
    if ((d->caps & DISPLAY_CAP_CURSOR) &&
        (!d->cursor_define || !d->cursor_move || !d->cursor_show)) return 0;
    if ((d->caps & DISPLAY_CAP_ACCEL_FILL) && !d->fill_rect) return 0;
    if ((d->caps & DISPLAY_CAP_ACCEL_COPY) && !d->copy_rect) return 0;
    if ((d->caps & DISPLAY_CAP_MODESET) &&
        (!d->mode_count || !d->mode_at || !d->set_mode)) return 0;
    if ((d->caps & DISPLAY_CAP_BACKLIGHT) &&
        (!d->backlight_get || !d->backlight_set)) return 0;
    if ((d->caps & DISPLAY_CAP_FLIP) &&
        (!d->scanout_count || !d->scanout_at || !d->flip || !d->scanout_live)) return 0;
    if ((d->caps & DISPLAY_CAP_SCALING) && !d->set_scaling) return 0;
    return 1;
}

static struct display_edid g_edid;
static int g_have_edid;

const struct display_edid *display_edid(void) { return g_have_edid ? &g_edid : 0; }

void display_log_edid(const struct display_edid *e) {
    // The listed modes, one line: what a driver could set for real.
    char ml[200];
    struct k_text mt;
    K_TEXT_OVER(&mt, ml);
    for (int i = 0; i < e->mode_count && mt.len < sizeof ml - 16; i++)
        k_append(&mt, " %ux%u@%u", e->mode[i].w, e->mode[i].h, e->mode[i].hz);
    klog_printf("display: EDID lists%s%s (%u extension block(s))\n",
                mt.len ? "" : " no modes", ml, e->extensions);
    klog_printf("display: EDID %s %04x \"%s\" %s %ux%u cm, %d detailed timing(s)\n",
                e->vendor, e->product, e->name,
                e->digital ? "digital" : "analog",
                e->width_cm, e->height_cm, e->timing_count);
    for (int i = 0; i < e->timing_count; i++) {
        const struct edid_timing *t = &e->timing[i];
        uint32_t mhz = edid_refresh_mhz(t);
        klog_printf("display: timing %d: %ux%u%s @ %u.%02u Hz, %u.%02u MHz, h %u %u %u %u v %u %u %u %u%s%s\n",
                    i, t->hactive, t->vactive, t->interlaced ? "i" : "",
                    mhz / 1000, (mhz % 1000) / 10,
                    t->pixel_khz / 1000, (t->pixel_khz % 1000) / 10,
                    t->hactive, t->hsync_off, t->hsync_w, t->hblank,
                    t->vactive, t->vsync_off, t->vsync_w, t->vblank,
                    t->hsync_pos ? " +hsync" : " -hsync", t->vsync_pos ? " +vsync" : " -vsync");
    }
    if (e->max_vhz)
        klog_printf("display: monitor limits: %u-%u Hz, %u-%u kHz lines, %u MHz pixel clock\n",
                    e->min_vhz, e->max_vhz, e->min_hkhz, e->max_hkhz, e->max_pixel_mhz);
}

// The EDID is a FACT about the monitor, so it is read here once and
// logged in the display layer's voice, whichever driver fetched the
// bytes. A block that fails to parse is logged as such -- a panel
// answering garbage is worth knowing about before a modeset trusts it.
static void read_edid(const struct display_driver *d) {
    static uint8_t raw[EDID_MAX];
    g_have_edid = 0;
    if (!d->read_edid) return;
    int n = d->read_edid(raw, sizeof raw);
    if (n <= 0) {
        klog_printf("display: no EDID from \"%s\"\n", d->name);
        return;
    }
    if (!edid_parse(raw, n, &g_edid)) {
        klog_printf(KLOG_ERR "display: EDID from \"%s\" rejected (%d bytes, header %02x %02x .. checksum %02x)\n",
                    d->name, n, raw[0], raw[1], raw[127]);
        return;
    }
    g_have_edid = 1;
    display_log_edid(&g_edid);
}

void display_reread_edid(void) { if (g_active) read_edid(g_active); }

// THE CARD THE ACTIVE DRIVER DRIVES, marked as its own on the bus: the
// one whose memory BAR holds the framebuffer, Linux's efifb rule, or --
// the framebuffer being ordinary RAM -- the one the driver names.
static struct pci_driver g_pci_owner;

static void own_card(const struct display_driver *d, uint64_t fb) {
    const struct pci_device *card = d->pci_card ? d->pci_card() : 0;
    for (int i = 0; !card && i < pci_device_count(); i++) {
        const struct pci_device *p = pci_device_at(i);
        for (int b = 0; p && b < 6; b++) {
            if (pci_bar_is_io(p->bar[b])) continue;
            uint64_t base = pci_bar_mem_addr(p, b), size = pci_bar_mem_size(p, b);
            if (base && fb >= base && fb - base < size) { card = p; break; }
        }
    }
    if (!card) {
        klog_printf("display: no PCI device holds the framebuffer at %#llx\n",
                    (unsigned long long)fb);
        return;
    }
    g_pci_owner.name = d->name;
    if (pci_device_claim(pci_device_index(card), &g_pci_owner))
        klog_printf("display: %02x:%02x.%u %04x:%04x is %s's\n", card->bus, card->device,
                    card->function, card->vendor_id, card->device_id, d->name);
}

int display_probe(void) {
    for (int i = 0; i < g_count; i++) {
        const struct display_driver *d = g_drivers[i];
        if (!caps_are_honest(d)) {
            klog_printf("display: driver \"%s\" advertises capabilities it lacks -- skipped\n",
                         d && d->name ? d->name : "(unnamed)");
            continue;
        }
        if (!d->probe()) continue;

        g_active = d;
        driver_bound(d->name, "fb0");   // the one actually driving it
        struct display_surface s;
        d->get_surface(&s);
        own_card(d, s.addr);

        // Ask for the framebuffer to be write-combining before anything
        // draws. On real hardware it is uncached MMIO otherwise, and the
        // cost is not subtle -- see paging_set_write_combining(). This is
        // the right place for it precisely because it is the first point
        // where the surface's address and extent are both known, and it
        // has to hold for whichever driver claimed, not just vesafb.
        g_wc = paging_set_write_combining(s.addr, (uint64_t)s.pitch * s.height);

        klog_printf("display: using \"%s\" -- %ux%u x%u pitch %u, caps:%s%s%s%s%s%s%s%s\n",
                     d->name, s.width, s.height, (unsigned)s.bpp, s.pitch,
                     (d->caps & DISPLAY_CAP_NEEDS_FLUSH) ? " flush" : "",
                     (d->caps & DISPLAY_CAP_CURSOR)      ? " cursor" : "",
                     (d->caps & DISPLAY_CAP_ACCEL_FILL)  ? " fill" : "",
                     (d->caps & DISPLAY_CAP_ACCEL_COPY)  ? " copy" : "",
                     (d->caps & DISPLAY_CAP_MODESET)     ? " modeset" : "",
                     (d->caps & DISPLAY_CAP_BACKLIGHT)   ? " backlight" : "",
                     (d->caps & DISPLAY_CAP_FLIP)        ? " flip" : "",
                     (d->caps & DISPLAY_CAP_SCALING)     ? " scaling" : "");
        klog_printf("display: framebuffer write-combining: %s\n", paging_wc_name(g_wc));
        read_edid(d);
        return 1;
    }
    klog_write("display: no driver claimed the hardware\n");
    return 0;
}

const struct display_driver *display_active(void) { return g_active; }

int display_write_combining(void) { return g_wc; }

// --- the mode a modesetting driver should aim for ---------------------

// What the multiboot2 header asks GRUB for (boot.asm). Kept in step by
// hand: the header is assembled, so it cannot share a constant with C.
#define DISPLAY_DEFAULT_W 1280
#define DISPLAY_DEFAULT_H 720

// The largest mode this OS will ask for. It used to be 1920x1080
// because gfx.c's back buffer was a fixed array of exactly that many
// pixels; that array is allocated from the frame allocator now (see
// gfx.c's `back_buffer`), so the ceiling is a policy rather than a
// hard limit -- 4K at 4 bytes a pixel is 33 MiB of contiguous frames
// for the back buffer alone, plus whatever the adapter needs, and
// past that the numbers stop being sensible on a machine this OS
// boots on.
//
// Raising it is not free elsewhere: a mode wider than vga.c's
// SB_COLS columns truncates console scrollback, and a window still
// cannot exceed WIN_CLIENT_MAX_W/H (abi/win_proto.h). Both of those
// were raised alongside this; a future rise has to check them again.
#define DISPLAY_MAX_W 3840
#define DISPLAY_MAX_H 2160

// The standard sizes, largest first. Deliberately common VESA/panel
// geometries rather than a computed sequence: a mode a real BIOS or a
// virtual adapter actually offers is what makes a fallback useful.
static const struct { int w, h; } DISPLAY_LADDER[] = {
    { 3840, 2160 },
    { 2560, 1440 },
    { 1920, 1080 },
    { 1600, 900 },
    { 1366, 768 },
    { 1280, 1024 },
    { 1280, 720 },
    { 1024, 768 },
    { 800, 600 },
    { 640, 480 },
};
#define DISPLAY_LADDER_COUNT ((int)(sizeof DISPLAY_LADDER / sizeof DISPLAY_LADDER[0]))

void display_preferred_mode(int *out_w, int *out_h) {
    int w = DISPLAY_DEFAULT_W, h = DISPLAY_DEFAULT_H;

    // `video=<W>x<H>` on the GRUB line. Parsed rather than matched by
    // substring like the other boot flags, because it carries values --
    // and a value that does not parse is IGNORED, leaving the default,
    // rather than being guessed at (the toolkit's rule: a parser
    // rejects rather than guesses).
    const char *cmdline = multiboot_cmdline();
    const char *p = cmdline ? k_strstr(cmdline, "video=") : 0;
    if (p) {
        p += 6;
        uint32_t vw = 0, vh = 0;
        const char *x = p;
        while (k_isdigit(*x)) { vw = vw * 10 + (uint32_t)(*x - '0'); x++; }
        if (*x == 'x' || *x == 'X') {
            x++;
            while (k_isdigit(*x)) { vh = vh * 10 + (uint32_t)(*x - '0'); x++; }
        }
        if (vw >= 640 && vh >= 480 && vw <= DISPLAY_MAX_W && vh <= DISPLAY_MAX_H) {
            w = (int)vw;
            h = (int)vh;
        } else if (vw || vh) {
            klog_printf("display: ignoring video=%ux%u -- outside 640x480..%dx%d\n",
                         vw, vh, DISPLAY_MAX_W, DISPLAY_MAX_H);
        }
    }

    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
}

int display_mode_candidate(int index, int *out_w, int *out_h) {
    int pw, ph;
    display_preferred_mode(&pw, &ph);
    if (index < 0) return 0;
    if (index == 0) {
        if (out_w) *out_w = pw;
        if (out_h) *out_h = ph;
        return 1;
    }

    // Walk the ladder, skipping anything at or above the preferred
    // size: index 0 already offered that, and a fallback that went
    // BIGGER would be ignoring what was asked for.
    int seen = 0;
    for (int i = 0; i < DISPLAY_LADDER_COUNT; i++) {
        if (DISPLAY_LADDER[i].w >= pw && DISPLAY_LADDER[i].h >= ph) continue;
        seen++;
        if (seen == index) {
            if (out_w) *out_w = DISPLAY_LADDER[i].w;
            if (out_h) *out_h = DISPLAY_LADDER[i].h;
            return 1;
        }
    }
    return 0;
}

int display_ladder_mode(int index, int *out_w, int *out_h) {
    if (index < 0 || index >= DISPLAY_LADDER_COUNT) return 0;
    if (out_w) *out_w = DISPLAY_LADDER[index].w;
    if (out_h) *out_h = DISPLAY_LADDER[index].h;
    return 1;
}

void display_refresh_write_combining(void) {
    if (!g_active) return;
    struct display_surface s;
    g_active->get_surface(&s);
    g_wc = paging_set_write_combining(s.addr, (uint64_t)s.pitch * s.height);
}

int display_has(uint32_t cap) {
    return g_active && (g_active->caps & cap) != 0;
}

void display_get_surface(struct display_surface *out) {
    if (!out) return;
    if (!g_active) {
        out->addr = 0; out->pitch = 0; out->width = 0; out->height = 0; out->bpp = 0;
        return;
    }
    g_active->get_surface(out);
}

void display_flush(int x, int y, int w, int h) {
    if (!display_has(DISPLAY_CAP_NEEDS_FLUSH)) return; // scanned continuously
    if (w <= 0 || h <= 0) return;
    g_active->flush(x, y, w, h);
}

int display_cursor_define(const uint32_t *argb, int w, int h, int hot_x, int hot_y) {
    if (!display_has(DISPLAY_CAP_CURSOR)) return 0;
    return g_active->cursor_define(argb, w, h, hot_x, hot_y);
}

void display_cursor_move(int x, int y) {
    if (!display_has(DISPLAY_CAP_CURSOR)) return;
    g_active->cursor_move(x, y);
}

void display_cursor_show(int on) {
    if (!display_has(DISPLAY_CAP_CURSOR)) return;
    g_active->cursor_show(on);
}

int display_fill_rect(int x, int y, int w, int h, uint32_t color) {
    if (!display_has(DISPLAY_CAP_ACCEL_FILL)) return 0;
    g_active->fill_rect(x, y, w, h, color);
    return 1;
}

int display_copy_rect(int sx, int sy, int dx, int dy, int w, int h) {
    if (!display_has(DISPLAY_CAP_ACCEL_COPY)) return 0;
    g_active->copy_rect(sx, sy, dx, dy, w, h);
    return 1;
}

int display_mode_count(void) {
    return display_has(DISPLAY_CAP_MODESET) ? g_active->mode_count() : 0;
}

void display_mode_at(int index, struct display_mode *out) {
    if (!out) return;
    if (!display_has(DISPLAY_CAP_MODESET)) {
        // Not a failure: a fixed-mode driver has exactly one, its own.
        struct display_surface s;
        display_get_surface(&s);
        out->width = s.width; out->height = s.height; out->bpp = s.bpp;
        return;
    }
    g_active->mode_at(index, out);
}

int display_set_mode(const struct display_mode *mode) {
    if (!display_has(DISPLAY_CAP_MODESET) || !mode) return 0;
    return g_active->set_mode(mode);
}

uint32_t display_refresh_mhz(void) {
    if (!g_active) return 0;
    if (g_active->refresh_mhz) return g_active->refresh_mhz();
    // A panel's own, which a scaled mode runs at too.
    return g_have_edid && g_edid.timing_count ? edid_refresh_mhz(&g_edid.timing[0]) : 0;
}

int display_rate_at(uint32_t w, uint32_t h, int index) {
    return display_has(DISPLAY_CAP_MODESET) && g_active->rate_at ? g_active->rate_at(w, h, index) : 0;
}

int display_rate_name(uint32_t mhz, int (*at)(int index)) {
    for (int i = 0, hz; at && (hz = at(i)); i++) {
        uint32_t listed = (uint32_t)hz * 1000;
        if ((mhz > listed ? mhz - listed : listed - mhz) < 1000) return hz;
    }
    return (int)((mhz + 500) / 1000);
}

int display_backlight_get(void) {
    if (!display_has(DISPLAY_CAP_BACKLIGHT)) return -1;
    return g_active->backlight_get();
}

// The screen off (display_power_set()): 0 on, 1 by the panel's own
// sequence, 2 by the backlight alone -- whose level to restore is kept.
static int g_dark;
static int g_dark_level = -1;

int display_backlight_set(int percent) {
    if (!display_has(DISPLAY_CAP_BACKLIGHT)) return 0;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    // Dark by the backlight: the new level is the one to come back to.
    if (g_dark == 2) { g_dark_level = percent; return 1; }
    return g_active->backlight_set(percent);
}

int display_power_get(void) { return !g_dark; }

// A panel's way back SLEEPS (intel_modeset.c), so a second caller can
// arrive mid-sequence: one turning it off then would read g_dark as
// "already off" and be lost. A panic takes nothing, as the driver's.
static struct kmutex g_power_lock;
static int power_set(int on);

int display_power_set(int on) {
    int held = !panic_owned_here();
    if (held) kmutex_lock(&g_power_lock);
    int r = power_set(on);
    if (held) kmutex_unlock(&g_power_lock);
    return r;
}

static int power_set(int on) {
    if (!g_active) return 0;
    if (on == !g_dark) return 1;
    if (!on) {
        int r = g_active->panel_power ? g_active->panel_power(0) : -1;
        if (r >= 0) {
            g_dark = 1;   // even a half-done sequence must take the way back
            klog_printf("display: screen off -- the panel %s\n", r ? "powered down" : "only partly down");
            return 1;
        }
        if (!display_has(DISPLAY_CAP_BACKLIGHT)) return 0;
        g_dark_level = g_active->backlight_get();
        g_active->backlight_set(0);
        g_dark = 2;
        klog_write("display: screen off -- backlight to 0\n");
        return 1;
    }
    if (g_dark == 1) {
        int r = g_active->panel_power(1);
        klog_printf("display: screen on -- the panel %s\n", r > 0 ? "is back" : "did NOT come back cleanly");
    } else {
        if (g_dark_level >= 0) g_active->backlight_set(g_dark_level);
        klog_printf("display: screen on -- backlight to %d%%\n", g_dark_level);
    }
    g_dark = 0;
    return 1;
}

int display_scanout_count(void) {
    if (!display_has(DISPLAY_CAP_FLIP)) return g_active ? 1 : 0;
    return g_active->scanout_count();
}

void display_scanout_at(int index, struct display_surface *out) {
    if (!out) return;
    if (index == 0 || !display_has(DISPLAY_CAP_FLIP)) { display_get_surface(out); return; }
    g_active->scanout_at(index, out);
}

int display_flip(int index) {
    if (!display_has(DISPLAY_CAP_FLIP)) return index == 0 && g_active != 0;
    if (index < 0 || index >= g_active->scanout_count()) return 0;
    return g_active->flip(index);
}

int display_present(int index, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return display_flip(index);
    if (display_has(DISPLAY_CAP_FLIP) && g_active->present) {
        if (index < 0 || index >= g_active->scanout_count()) return 0;
        return g_active->present(index, x, y, w, h);
    }
    int ok = display_flip(index);
    display_flush(x, y, w, h);
    return ok;
}

static int g_scaling = DISPLAY_SCALING_ASPECT;

int display_scaling(void) { return g_scaling; }

int display_set_scaling(int mode) {
    if (mode < DISPLAY_SCALING_ASPECT || mode > DISPLAY_SCALING_CENTER) return 0;
    g_scaling = mode;
    if (display_has(DISPLAY_CAP_SCALING) && !g_active->set_scaling(mode))
        klog_printf("display: the driver did not re-place the mode for scaling %d\n", mode);
    return 1;
}

int display_scanout_live(void) {
    if (!display_has(DISPLAY_CAP_FLIP)) return 0;
    return g_active->scanout_live();
}

int display_vblank(struct display_vblank *out) {
    if (!g_active || !g_active->vblank) return 0;
    return g_active->vblank(out);
}

uint64_t display_graphics_bytes(void) {
    uint64_t n = gfx_back_buffer_bytes();
    if (g_active && g_active->ram_bytes) n += g_active->ram_bytes();
    return n;
}
