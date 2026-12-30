// Setting a mode on an NVIDIA GM20x: steps 3 and 4 of
// docs/design/nvidia-modeset-design.md, which says how the card changes
// one. Run by hand (`kernel.nvidia_mode`), never at boot.
//
// The core channel is TAKEN OVER FROM A RUNNING PICTURE, where nouveau
// resets the display engine first: the head keeps scanning while the
// channel under it is given our memory, and the DisplayPort link, which
// nothing here can train, stays up.
//
// The sequence and the register fields are nouveau's (gf119.c, nv50.c,
// ramht.c, usergf119.c, dispnv50/head907d.c; MIT, Red Hat Inc.; LICENSE,
// "Adapted code").
//
// THE INVARIANTS:
//   - no timing is sent that the monitor's own limits do not hold, asked
//     of it in the same call (timing_allowed(), in the one sender);
//   - every wait is bounded, and a failure says which stop it reached.
//     There is no way back to the firmware's mode but a restart, which is
//     the CALLER's to have arranged first.
#include "nvidia_internal.h"
#include "nvidia_mode.h"
#include "nvidia_readout.h"
#include "clocksource.h"
#include "errno.h"
#include "klog.h"
#include "kfmt.h"
#include "string.h"
#include "ktest.h"

// driver-none: beside vesafb, which drives the card until this is a driver

#define rd nv_rd
#define wr nv_wr

#define HEAD 0                          // the one the firmware lights
#define SOR  1
#define HEAD_REG(r) ((r) + HEAD * 0x800)
#define SOR_REG(r)  ((r) + SOR * 0x800)
#define ARMED(m)    (0x640000 + (m))    // a core method's value on the screen now
#define VPLL        (0x614140 + HEAD * 0x800)

// Our memory in the card's: past any framebuffer the firmware leaves
// (offset 0) and short of the tables at the top.
#define VRAM_BASE   0x0C000000u
#define VRAM_INST   0x00000u            // 64 KiB: the hash table, then the DMA object
#define VRAM_DMAOBJ 0x01000u
#define VRAM_PUSH   0x10000u
#define VRAM_LIMIT  0x0FFFFFFFu         // what the DMA object may show: BAR1's 256 MiB
#define HANDLE      0xF0000001u
#define HASH_BITS   9

struct raster { uint32_t khz, total, sync_end, blank_end, blank_start, hneg, vneg; };

// --- pure ------------------------------------------------------------------

void nvidia_mode_pll(uint32_t khz, uint32_t *p, uint32_t *n, uint32_t *m, uint32_t *f) {
    const uint32_t REF = 27000, VCO_MAX = 1200000;   // this card's BIOS; every GM20x's seen
    *p = VCO_MAX / khz;
    if (*p > 63) *p = 63;
    if (*p < 1) *p = 1;
    *m = 1;                                          // 27 MHz is inside the input's 25-75
    uint32_t vco = khz * *p;
    *n = vco / REF;
    if (vco % REF < REF / 2) (*n)--;
    uint32_t rest = vco - *n * REF;
    *f = ((uint32_t)(((uint64_t)rest << 13) + REF / 2) / REF - 4096) & 0xFFFF;
}

uint32_t nvidia_mode_watermark(uint32_t khz, uint32_t link_kbps, uint32_t lanes) {
    const uint64_t SYMBOL = 100000;
    uint64_t ratio = (uint64_t)(khz * 3 / lanes) * SYMBOL / link_kbps;   // 24-bit pixels
    if (ratio >= SYMBOL) return 0;                                       // more than the link carries
    return (uint32_t)((SYMBOL - ratio) * 64 * ratio / SYMBOL / SYMBOL + 6);
}

uint32_t nvidia_mode_hash(uint32_t handle) {
    uint32_t h = 0;
    for (; handle; handle >>= HASH_BITS) h ^= handle & ((1u << HASH_BITS) - 1);
    return h;                                        // channel 0 adds nothing
}

static struct raster raster_of(const struct edid_timing *t) {
    uint32_t hse = t->hsync_w - 1u, vse = t->vsync_w - 1u;
    uint32_t hbe = (uint32_t)t->hblank - t->hsync_off - 1, vbe = (uint32_t)t->vblank - t->vsync_off - 1;
    return (struct raster){
        .khz = t->pixel_khz, .total = edid_vtotal(t) << 16 | edid_htotal(t),
        .sync_end = vse << 16 | hse, .blank_end = vbe << 16 | hbe,
        .blank_start = (vbe + t->vactive) << 16 | (hbe + t->hactive),
        .hneg = !t->hsync_pos, .vneg = !t->vsync_pos,
    };
}

int nvidia_mode_allowed(const struct edid_timing *t, const struct display_edid *e) {
    if (!e || !e->max_vhz || !e->max_hkhz || !e->max_pixel_mhz || !t->pixel_khz) return 0;
    uint32_t ht = edid_htotal(t), vt = edid_vtotal(t);
    if (!ht || !vt) return 0;
    uint32_t hhz = t->pixel_khz * 1000 / ht, vmhz = edid_refresh_mhz(t);
    return t->pixel_khz <= e->max_pixel_mhz * 1000u && hhz >= e->min_hkhz * 1000u &&
           hhz <= e->max_hkhz * 1000u && vmhz >= e->min_vhz * 1000u && vmhz <= e->max_vhz * 1000u;
}

// --- the card's memory, through the BAR0 window ------------------------------

static void vram_wr(uint32_t off, uint32_t v) { wr(0x700000 + off, v); }

static int vram_open(uint32_t *saved) {
    *saved = rd(0x001700);
    wr(0x001700, VRAM_BASE >> 16);
    vram_wr(VRAM_PUSH, 0x5AFE1234);
    return rd(0x700000 + VRAM_PUSH) == 0x5AFE1234;
}

static int wait_for(uint32_t reg, uint32_t bits, uint32_t want, uint32_t ms) {
    uint64_t end = clocksource_now_ns() + (uint64_t)ms * 1000000;
    while ((rd(reg) & bits) != want)
        if (clocksource_now_ns() > end) return 0;
    return 1;
}

// --- the commands -----------------------------------------------------------

#define PUSH_MAX 96
static uint32_t g_push[PUSH_MAX];
static int g_npush;

static void method(uint32_t m, uint32_t v) {
    if (g_npush + 2 > PUSH_MAX) return;
    g_push[g_npush++] = 1u << 18 | m;
    g_push[g_npush++] = v;
}

// The core methods that are a head's own state, but for the ones built
// below: sent back as they are on the screen.
static const uint16_t KEEP[] = {
    0x408, 0x410, 0x424, 0x42c, 0x448, 0x44c, 0x454, 0x460, 0x46c, 0x470, 0x480, 0x494, 0x498, 0x4a0, 0x4b0,
    0x4d0, 0x4d4,
};

// A picture w x h of the framebuffer at offset 0, on `r`.
static void build(const struct raster *r, uint32_t w, uint32_t h) {
    g_npush = 0;
    method(0x084, 0);                                    // no notifier
    method(0x200 + SOR * 0x20, rd(ARMED(0x200 + SOR * 0x20)));
    for (unsigned i = 0; i < sizeof KEEP / sizeof KEEP[0]; i++) method(KEEP[i], rd(ARMED(KEEP[i])));
    method(0x404, (rd(ARMED(0x404)) & ~0x18u) | r->hneg << 3 | r->vneg << 4);
    method(0x414, r->total);
    method(0x418, r->sync_end);
    method(0x41c, r->blank_end);
    method(0x420, r->blank_start);
    method(0x450, r->khz * 1000);
    method(0x458, r->khz * 1000);
    method(0x468, h << 16 | w);
    method(0x474, HANDLE);
    method(0x45c, rd(ARMED(0x45c)) ? HANDLE : 0);        // the gamma table's memory, if it has one
    method(0x4b8, h << 16 | w);
    method(0x4c0, h << 16 | w);
    method(0x4c4, h << 16 | w);
    method(0x4c8, h << 16 | w);
    method(0x080, 0);                                    // UPDATE: take it all at once
}

// --- the three stops ----------------------------------------------------------

// The power sequencer's program, the video BIOS's for this output.
static const uint32_t SEQUENCER[16] = {
    0x00000000, 0x00001032, 0x0040a000, 0x00408000, 0x00408000, 0x00408000, 0x00408000, 0x00408000,
    0x00002000, 0x00801032, 0x00809096, 0x00808000, 0x00808000, 0x00808000, 0x00808000, 0x00808000,
};

// One register brought to a value, or (`dry`) what that would change.
static void put(int dry, const char *what, uint32_t reg, uint32_t v) {
    uint32_t now = rd(reg);
    if (dry) klog_printf("nvidia: would set %06x %s: %08x -> %08x%s\n", reg, what, now, v, now == v ? " (same)" : "");
    else wr(reg, v);
}

static void stop_two(int dry, uint32_t khz, int clock) {
    put(dry, "link off", HEAD_REG(0x616600), rd(HEAD_REG(0x616600)) & ~1u);
    if (clock) {
        uint32_t p, n, m, f;
        nvidia_mode_pll(khz, &p, &n, &m, &f);
        put(dry, "pll mode", VPLL + 0x0c, rd(VPLL + 0x0c) | 0x100);
        put(dry, "pll p,n,m", VPLL + 0x04, p << 16 | n << 8 | m);
        put(dry, "pll fraction", VPLL + 0x10, f << 16);
    }
    uint32_t dp = rd(SOR_REG(0x61c10c) + 0x80);          // link B's
    uint32_t lanes = (dp >> 16 & 0xF) == 0xF ? 4 : (dp >> 16 & 0xF) == 3 ? 2 : 1;
    uint32_t kbps = (rd(SOR_REG(0x612300)) >> 18 & 0x1F) * 27000;
    put(dry, "link on", HEAD_REG(0x616600), (rd(HEAD_REG(0x616600)) & 0xBF00BFFEu) | (dp & 0x40FF4001u));
    for (int i = 0; i < 16; i++)
        if (rd(SOR_REG(0x61c040) + 4 * (uint32_t)i) != SEQUENCER[i])
            put(dry, "sequencer", SOR_REG(0x61c040) + 4 * (uint32_t)i, SEQUENCER[i]);
    put(dry, "head divider", HEAD_REG(0x612200), rd(HEAD_REG(0x612200)) & ~0xFu);
    if (kbps)
        put(dry, "watermark", HEAD_REG(0x616610),
            (rd(HEAD_REG(0x616610)) & ~0x0800003Fu) | 0x08000000u | nvidia_mode_watermark(khz, kbps, lanes));
    put(dry, "output divider", SOR_REG(0x612300), rd(SOR_REG(0x612300)) & ~0x707u);
}

// Answers the card until the commands are taken and nothing is pending.
// The number of stops answered, or -1.
static int answer_stops(uint32_t khz, uint32_t put_at) {
    int stops = 0, seen = 0;
    uint64_t end = clocksource_now_ns() + 3000000000ull, quiet = 0;
    for (;;) {
        uint64_t now = clocksource_now_ns();
        if (rd(0x610088) & 2) {
            klog_printf(KLOG_ERR "nvidia: the card refused a command: %#x data %#x code %#x\n", rd(0x6101f0),
                        rd(0x6101f4), rd(0x6101f8));
            wr(0x61009c, 1);
            wr(0x6101f0, 0x90000000);
            return -1;
        }
        uint32_t pending = rd(0x6100ac) & 7;
        if (pending) {
            uint32_t what = rd(0x6101d4 + HEAD * 0x800);
            wr(0x6100ac, pending);
            klog_printf("nvidia: stop %#x, head %#x\n", pending, what);
            if (pending & 2 && what & 0x11000) stop_two(0, khz, (what & 0x10000) != 0);
            for (int h = 0; h < 4; h++) wr(0x6101d4 + (uint32_t)h * 0x800, 0);
            wr(0x6101d0, 0x80000000);
            stops++;
            seen |= (int)pending;
            quiet = 0;
        } else if (rd(0x640004) == put_at && !(rd(0x610490) & 0x80000000u)) {
            // Taken; a stop may still follow, so it stays quiet for a while first.
            if (!quiet) quiet = now;
            else if (now - quiet > 200000000ull && (!seen || seen & 4)) return stops;
        }
        if (now > end) {
            klog_printf(KLOG_ERR "nvidia: no end to it: %d stop(s), get %#x put %#x, channel %#x\n", stops,
                        rd(0x640004), put_at, rd(0x610490));
            return -1;
        }
    }
}

// --- taking the channel --------------------------------------------------------

static int take_channel(void) {
    wr(0x000140, 0);                                      // no interrupt line: this polls
    wr(0x6100b0, 0);
    // THE FIRMWARE'S CHANNEL IS NOT STOPPED: it never says it has, and ours
    // is started over it. Only one a driver started (bit 4) is stopped.
    if (rd(0x610490) & 0x10) {
        wr(0x610490, rd(0x610490) & ~0x10u);
        wr(0x610490, rd(0x610490) & ~0x03u);
        if (!wait_for(0x610490, 0x001E0000, 0, 2000)) {
            klog_printf(KLOG_ERR "nvidia: our earlier channel does not stop (%#x)\n", rd(0x610490));
            return 0;
        }
    }
    if (rd(0x6100ac) & 0x100) {                           // the video BIOS still owns the display
        wr(0x6100ac, 0x100);
        wr(0x6194e8, rd(0x6194e8) & ~1u);
        if (!wait_for(0x6194e8, 2, 0, 2000)) return 0;
    }
    // The hash table (empty is all zeroes) and the one object in it: the
    // card's own memory, linear.
    for (uint32_t i = 0; i < 0x1000; i += 4) vram_wr(VRAM_INST + i, 0);
    uint32_t slot = nvidia_mode_hash(HANDLE) * 8;
    vram_wr(VRAM_INST + slot, HANDLE);
    vram_wr(VRAM_INST + slot + 4, VRAM_DMAOBJ << 9 | 1);
    static const uint32_t OBJECT[6] = { 0x49, 0, VRAM_LIMIT >> 8, 0, 0, 0 };
    for (uint32_t i = 0; i < 6; i++) vram_wr(VRAM_INST + VRAM_DMAOBJ + i * 4, OBJECT[i]);
    wr(0x070000, 1);
    if (!wait_for(0x070000, 2, 0, 2000)) return 0;

    // What each head and output can do, told to the channel.
    for (uint32_t h = 0; h < 4; h++)
        for (uint32_t i = 0; i < 12; i += 4) wr(0x6101b4 + h * 0x800 + i, rd(0x616104 + h * 0x800 + i));
    for (uint32_t d = 0; d < 3; d++) wr(0x6101c0 + d * 0x800, rd(0x61a000 + d * 0x800));
    for (uint32_t s = 0; s < 4; s++) wr(0x6301c4 + s * 0x800, rd(0x61c000 + s * 0x800));

    wr(0x610010, (VRAM_BASE + VRAM_INST) >> 8 | 9);
    wr(0x610090, 0);
    wr(0x6100a0, 0);
    wr(0x6100b0, 0x307);
    wr(0x610494, (VRAM_BASE + VRAM_PUSH) >> 8 | 1);
    wr(0x610498, 0x00010000);
    wr(0x61049c, 1);
    wr(0x610490, rd(0x610490) | 0x10);
    wr(0x640000, 0);
    wr(0x610490, 0x01000013);
    if (!wait_for(0x610490, 0x80000000u, 0, 2000)) {
        klog_printf(KLOG_ERR "nvidia: our channel does not start (%#x)\n", rd(0x610490));
        return 0;
    }
    klog_printf("nvidia: the display channel is ours (%#x)\n", rd(0x610490));
    return 1;
}

static int send(uint32_t khz) {
    uint32_t window;
    int ok = 0;
    if (!vram_open(&window)) klog_printf(KLOG_ERR "nvidia: the card's memory does not hold what is written\n");
    else if (take_channel()) {
        for (int i = 0; i < g_npush; i++) vram_wr(VRAM_PUSH + 4 * (uint32_t)i, g_push[i]);
        wr(0x070000, 1);
        if (wait_for(0x070000, 2, 0, 2000)) {
            wr(0x640000, (uint32_t)g_npush * 4);
            int stops = answer_stops(khz, (uint32_t)g_npush * 4);
            if (stops >= 0) klog_printf("nvidia: %d commands taken, %d stop(s)\n", g_npush / 2, stops);
            ok = stops >= 0;
        }
    }
    wr(0x001700, window);
    return ok;
}

// 640x400 at 70 Hz: what a VGA card sends for 320x200 (IBM's, not in DMT).
static const struct edid_timing VGA_400 = {
    .pixel_khz = 25175, .hactive = 640, .hblank = 160, .hsync_off = 16, .hsync_w = 96,
    .vactive = 400, .vblank = 49, .vsync_off = 12, .vsync_w = 2, .vsync_pos = 1,
};

int nvidia_mode_run(const char *what) {
    int dry = k_strcmp(what, "plan") == 0 || k_strcmp(what, "plan400") == 0;
    int vga = k_strcmp(what, "640x400") == 0 || k_strcmp(what, "plan400") == 0;
    if (!nv_attach() || !nvidia_readout_monitor()) return 0;
    const struct display_edid *e = nv_monitor();
    // The mode on screen must be the monitor's own first timing: the one
    // case measured, and what "the same again" sends.
    if (!e || !e->timing_count) return 0;
    const struct edid_timing *t = vga ? &VGA_400 : &e->timing[0];
    struct raster r = raster_of(t), first = raster_of(&e->timing[0]);
    if (rd(ARMED(0x414)) != first.total || rd(ARMED(0x200 + SOR * 0x20)) != 0x901u) {
        klog_printf("nvidia: not the picture this was written for (total %#x, output %#x)\n", rd(ARMED(0x414)),
                    rd(ARMED(0x200 + SOR * 0x20)));
        return 0;
    }
    if (!nvidia_mode_allowed(t, e)) {
        klog_printf(KLOG_ERR "nvidia: %ux%u is outside the monitor's limits -- not sent\n", t->hactive, t->vactive);
        return 0;
    }
    build(&r, t->hactive, t->vactive);
    if (!dry) return send(r.khz) && nvidia_readout_state();
    for (int i = 0; i < g_npush; i += 2) {
        uint32_t m = g_push[i] & 0xFFC, now = rd(ARMED(m));
        klog_printf("nvidia: would send %03x %08x%s\n", m, g_push[i + 1], now == g_push[i + 1] ? "" : " (new)");
    }
    stop_two(1, r.khz, 1);
    klog_printf("nvidia: channel %#x, interrupts %#x %#x, link %#x %#x\n", rd(0x610490), rd(0x000140), rd(0x000100),
                rd(SOR_REG(0x61c10c) + 0x80), rd(SOR_REG(0x612300)));
    return 1;
}

// --- KTESTs -------------------------------------------------------------------

KTEST("nvidia", "the pixel clock's numbers are the firmware's own") {
    uint32_t p, n, m, f;
    nvidia_mode_pll(56250, &p, &n, &m, &f);              // read off a GTX 970 at 800x600, 85 Hz
    KTEST_ASSERT_EQ(p, 21u);
    KTEST_ASSERT_EQ(n, 43u);
    KTEST_ASSERT_EQ(m, 1u);
    KTEST_ASSERT_EQ(f, 0x800u);
    nvidia_mode_pll(25175, &p, &n, &m, &f);
    KTEST_ASSERT_EQ(p, 47u);
    KTEST_ASSERT_EQ(f, 0xA57u);
    nvidia_mode_pll(1000, &p, &n, &m, &f);
    KTEST_ASSERT_EQ(p, 63u);                              // the divider's limit
}

KTEST("nvidia", "a timing becomes the head's numbers, as the firmware set them") {
    static const struct edid_timing T = { .pixel_khz = 56250, .hactive = 800, .hblank = 248, .hsync_off = 32,
        .hsync_w = 64, .vactive = 600, .vblank = 31, .vsync_off = 1, .vsync_w = 3 };
    struct raster r = raster_of(&T);
    KTEST_ASSERT_EQ(r.total, 631u << 16 | 1048);
    KTEST_ASSERT_EQ(r.sync_end, 2u << 16 | 63);
    KTEST_ASSERT_EQ(r.blank_end, 29u << 16 | 215);
    KTEST_ASSERT_EQ(r.blank_start, 629u << 16 | 1015);
}

KTEST("nvidia", "no timing past the monitor's limits, and none without limits") {
    struct display_edid e;
    k_memset(&e, 0, sizeof e);
    KTEST_ASSERT(!nvidia_mode_allowed(&VGA_400, &e));    // it told none
    e.min_vhz = 50; e.max_vhz = 120; e.min_hkhz = 30; e.max_hkhz = 61; e.max_pixel_mhz = 80;
    KTEST_ASSERT(nvidia_mode_allowed(&VGA_400, &e));     // 31.5 kHz, 70 Hz
    struct edid_timing t;
    KTEST_ASSERT(edid_dmt_timing(1280, 1024, 60, &t));
    KTEST_ASSERT(!nvidia_mode_allowed(&t, &e));          // 108 MHz, 64 kHz
    e.max_pixel_mhz = 200;
    KTEST_ASSERT(!nvidia_mode_allowed(&t, &e));          // the lines alone
    e.min_hkhz = 32;
    KTEST_ASSERT(!nvidia_mode_allowed(&VGA_400, &e));    // too slow is refused too
    KTEST_ASSERT(!nvidia_mode_allowed(&VGA_400, 0));
}

KTEST("nvidia", "the link's watermark is the firmware's within one, and 0 past what it carries") {
    uint32_t w = nvidia_mode_watermark(56250, 162000, 2);
    KTEST_ASSERT(w >= 0x14 && w <= 0x15);                // the firmware's is 0x14
    KTEST_ASSERT_EQ(nvidia_mode_watermark(120000, 162000, 2), 0u);
}
