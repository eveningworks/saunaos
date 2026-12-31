// Setting a mode on an NVIDIA GM20x, for its display driver
// (nvidia_display.c); docs/design/nvidia-modeset-design.md says how the
// card changes one. Never at boot.
//
// The core channel is TAKEN OVER FROM A RUNNING PICTURE at the first
// change, where nouveau resets the display engine first: the head keeps
// scanning while the channel under it is given our memory, and the
// DisplayPort link, which nothing here can train, stays up. From then on
// the channel is ours and every change goes into the same ring.
//
// The sequence and the register fields are nouveau's (gf119.c, nv50.c,
// ramht.c, usergf119.c, dispnv50/head907d.c; MIT, Red Hat Inc.; LICENSE,
// "Adapted code").
//
// THE INVARIANTS:
//   - no timing is sent that the monitor's own limits do not hold, asked
//     of it in the same call (set(), the one sender);
//   - every wait is bounded, and a failure says which stop it reached,
//     then sends the mode that was there. If that fails too, only a
//     restart brings a picture back.
#include "nvidia_internal.h"
#include "nvidia_mode.h"
#include "nvidia_readout.h"
#include "clocksource.h"
#include "errno.h"
#include "klog.h"
#include "kfmt.h"
#include "string.h"
#include "ktest.h"

// driver-none: nvidia_display.c is the driver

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
#define PUSH_BYTES  0x1000u             // the ring: the one page the channel is told of
#define PUSH_JUMP   0x20000000u         // a command: go on at offset 0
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

// The link as the firmware trained it: what one lane carries, and how many.
static void link_of(uint32_t *kbps, uint32_t *lanes) {
    uint32_t on = rd(SOR_REG(0x61c10c) + 0x80) >> 16 & 0xF;   // link B's
    *lanes = on == 0xF ? 4 : on == 3 ? 2 : 1;
    *kbps = (rd(SOR_REG(0x612300)) >> 18 & 0x1F) * 27000;
}

// Short of the monitor's own limit, for a timing out of the table: 1024x768 at
// 75 Hz is 60.0 kHz of the Compaq S510's 61, and every other refresh of it
// came out dark (2026-12-31, either sync polarity; 70 Hz did not, nor 75 Hz
// at 640x480). Why is not established.
#define LINE_MARGIN_PCT 5
// The fastest rate picked when none is asked for: past it a CRT gains nothing
// for the eye, and 640x480 at 85 Hz came out taller than the S510's glass.
#define PICK_HZ 75

static int has_margin(const struct edid_timing *t, const struct display_edid *e) {
    return t->pixel_khz * 1000 / edid_htotal(t) <= e->max_hkhz * 10u * (100 - LINE_MARGIN_PCT);
}

int nvidia_mode_pick(uint32_t w, uint32_t h, uint32_t hz, const struct display_edid *e, uint32_t link_kbps,
                     uint32_t lanes, struct edid_timing *out) {
    // The monitor's own first timing, in its own numbers: the firmware's mode.
    if (e && e->timing_count && e->timing[0].hactive == w && e->timing[0].vactive == h &&
        (!hz || (edid_refresh_mhz(&e->timing[0]) + 500) / 1000 == hz) && nvidia_mode_allowed(&e->timing[0], e)) {
        k_memcpy(out, &e->timing[0], sizeof *out);
        return 1;
    }
    struct edid_mode m;
    struct edid_timing t;
    int found = 0;
    for (int i = 0; edid_dmt_at(i, &m, &t); i++) {        // ascending: the last that fits is the fastest
        if (m.w != w || m.h != h || (hz ? m.hz != hz : m.hz > PICK_HZ)) continue;
        if (!nvidia_mode_allowed(&t, e) || !has_margin(&t, e) || !nvidia_mode_watermark(t.pixel_khz, link_kbps, lanes)) continue;
        k_memcpy(out, &t, sizeof *out);
        found = 1;
    }
    return found;
}

int nvidia_mode_find(uint32_t w, uint32_t h, uint32_t hz, struct edid_timing *out) {
    uint32_t kbps, lanes;
    link_of(&kbps, &lanes);
    return kbps && nvidia_mode_pick(w, h, hz, nv_monitor(), kbps, lanes, out);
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
    0x408, 0x410, 0x424, 0x42c, 0x448, 0x44c, 0x454, 0x460, 0x470, 0x480, 0x494, 0x498, 0x4a0, 0x4b0,
    0x4d0, 0x4d4,
};

// A picture w x h of the framebuffer at offset 0, `pitch` bytes a line, on `r`.
static void build(const struct raster *r, uint32_t w, uint32_t h, uint32_t pitch) {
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
    method(0x46c, nvidia_mode_storage(pitch));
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
    uint32_t dp = rd(SOR_REG(0x61c10c) + 0x80), kbps, lanes;
    link_of(&kbps, &lanes);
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

static int g_channel;           // the ring is ours and running
static uint32_t g_ring;         // where the next command goes in it

// Room for the commands before the ring's end, or back to its start.
static int ring_room(void) {
    if (g_ring + (uint32_t)(g_npush + 1) * 4 <= PUSH_BYTES) return 1;
    vram_wr(VRAM_PUSH + g_ring, PUSH_JUMP);
    wr(0x070000, 1);
    if (!wait_for(0x070000, 2, 0, 2000)) return 0;
    wr(0x640000, 0);
    g_ring = 0;
    return wait_for(0x640004, ~0u, 0, 2000);
}

static int send(uint32_t khz) {
    uint32_t window;
    int ok = 0;
    if (!vram_open(&window)) {
        klog_printf(KLOG_ERR "nvidia: the card's memory does not hold what is written\n");
    } else {
        if (!g_channel) {
            g_ring = 0;
            g_channel = take_channel();
        }
        if (g_channel && ring_room()) {
            for (int i = 0; i < g_npush; i++) vram_wr(VRAM_PUSH + g_ring + 4 * (uint32_t)i, g_push[i]);
            wr(0x070000, 1);
            if (wait_for(0x070000, 2, 0, 2000)) {
                g_ring += (uint32_t)g_npush * 4;
                wr(0x640000, g_ring);
                int stops = answer_stops(khz, g_ring);
                if (stops >= 0) klog_printf("nvidia: %d commands taken, %d stop(s)\n", g_npush / 2, stops);
                ok = stops >= 0;
            }
        }
        if (!ok) g_channel = 0;                           // started anew the next time
    }
    wr(0x001700, window);
    return ok;
}

// --- what the driver calls -------------------------------------------------------

static struct edid_timing g_now;   // on the screen; pixel_khz 0: not known
static uint32_t g_now_pitch;

uint32_t nvidia_mode_storage(uint32_t pitch) { return 0x01000000u | pitch; }

int nvidia_mode_scans(uint32_t w, uint32_t h, uint32_t pitch) {
    if (rd(ARMED(0x200 + SOR * 0x20)) == 0x901u && rd(ARMED(0x460)) == 0 && rd(ARMED(0x468)) == (h << 16 | w) &&
        rd(ARMED(0x46c)) == nvidia_mode_storage(pitch))
        return 1;
    klog_printf("nvidia: not the picture this was written for (output %#x, offset %#x, size %#x, storage %#x)\n",
                rd(ARMED(0x200 + SOR * 0x20)), rd(ARMED(0x460)), rd(ARMED(0x468)), rd(ARMED(0x46c)));
    return 0;
}

static int shows_first_timing(const struct display_edid *e) {
    return e->timing_count && rd(ARMED(0x414)) == raster_of(&e->timing[0]).total &&
           rd(ARMED(0x450)) / 1000 == e->timing[0].pixel_khz;
}

uint32_t nvidia_mode_refresh_mhz(void) { return edid_refresh_mhz(&g_now); }

int nvidia_mode_adopt(uint32_t pitch) {
    if (!nv_monitor_choose(shows_first_timing)) return 0;
    k_memcpy(&g_now, &nv_monitor()->timing[0], sizeof g_now);
    g_now_pitch = pitch;
    return 1;
}

static int send_timing(const struct edid_timing *t, uint32_t pitch) {
    struct raster r = raster_of(t);
    build(&r, t->hactive, t->vactive, pitch);
    return send(r.khz);
}

// `t` NULL: the timing for w x h at hz.
static int set(const struct edid_timing *t, uint32_t w, uint32_t h, uint32_t hz, uint32_t pitch) {
    struct edid_timing found;
    if (!g_now.pixel_khz || pitch & 0xFF) return 0;
    if (!nv_monitor_ask()) {
        klog_printf(KLOG_ERR "nvidia: the monitor does not answer with its limits -- %ux%u not sent\n", w, h);
        return 0;
    }
    if (!t && nvidia_mode_find(w, h, hz, &found)) t = &found;
    if (!t || !nvidia_mode_allowed(t, nv_monitor())) {
        klog_printf(KLOG_ERR "nvidia: %ux%u is outside the monitor's limits -- not sent\n", w, h);
        return 0;
    }
    if (send_timing(t, pitch)) {
        k_memcpy(&g_now, t, sizeof g_now);
        g_now_pitch = pitch;
        return 1;
    }
    // Asked again: the monitor that gave these limits may not be the one the
    // old mode was for.
    int back = nvidia_mode_allowed(&g_now, nv_monitor()) && send_timing(&g_now, g_now_pitch);
    klog_printf(KLOG_ERR "nvidia: %ux%u failed; the mode before it %s\n", w, h,
                back ? "is back" : "did NOT come back -- restart the machine");
    return 0;
}

int nvidia_mode_set(uint32_t w, uint32_t h, uint32_t hz, uint32_t pitch) {
    nv_lock();
    int ok = set(0, w, h, hz, pitch);
    nv_unlock();
    return ok;
}

static int run(const char *what);
int nvidia_mode_run(const char *what) {
    nv_lock();
    int ok = run(what);
    nv_unlock();
    return ok;
}

static int run(const char *what) {
    if (!g_now.pixel_khz) return 0;
    if (k_strcmp(what, "same") == 0) {
        struct edid_timing t;
        k_memcpy(&t, &g_now, sizeof t);
        return set(&t, t.hactive, t.vactive, 0, g_now_pitch) && nvidia_readout_state();
    }
    struct edid_timing t;
    if (k_strcmp(what, "plan400") == 0) {
        if (!nvidia_mode_find(640, 400, 70, &t)) return 0;
    } else {
        k_memcpy(&t, &g_now, sizeof t);
    }
    struct raster r = raster_of(&t);
    build(&r, t.hactive, t.vactive, g_now_pitch);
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
    struct edid_timing vga;
    k_memset(&e, 0, sizeof e);
    KTEST_ASSERT(edid_dmt_timing(640, 400, 70, &vga));
    KTEST_ASSERT(!nvidia_mode_allowed(&vga, &e));        // it told none
    e.min_vhz = 50; e.max_vhz = 120; e.min_hkhz = 30; e.max_hkhz = 61; e.max_pixel_mhz = 80;
    KTEST_ASSERT(nvidia_mode_allowed(&vga, &e));     // 31.5 kHz, 70 Hz
    struct edid_timing t;
    KTEST_ASSERT(edid_dmt_timing(1280, 1024, 60, &t));
    KTEST_ASSERT(!nvidia_mode_allowed(&t, &e));          // 108 MHz, 64 kHz
    e.max_pixel_mhz = 200;
    KTEST_ASSERT(!nvidia_mode_allowed(&t, &e));          // the lines alone
    e.min_hkhz = 32;
    KTEST_ASSERT(!nvidia_mode_allowed(&vga, &e));    // too slow is refused too
    KTEST_ASSERT(!nvidia_mode_allowed(&vga, 0));
}

KTEST("nvidia", "the link's watermark is the firmware's within one, and 0 past what it carries") {
    uint32_t w = nvidia_mode_watermark(56250, 162000, 2);
    KTEST_ASSERT(w >= 0x14 && w <= 0x15);                // the firmware's is 0x14
    KTEST_ASSERT_EQ(nvidia_mode_watermark(120000, 162000, 2), 0u);
}

KTEST("nvidia", "a size gets the fastest rate the monitor and the link hold, or the rate asked for") {
    struct display_edid e;                                // the Compaq S510's
    struct edid_timing t;
    k_memset(&e, 0, sizeof e);
    e.min_vhz = 50; e.max_vhz = 120; e.min_hkhz = 30; e.max_hkhz = 61; e.max_pixel_mhz = 80;
    e.timing_count = 1;
    KTEST_ASSERT(edid_dmt_timing(800, 600, 85, &e.timing[0]));
    e.timing[0].hsync_pos = e.timing[0].vsync_pos = 0;    // its own polarity, not DMT's
    KTEST_ASSERT(nvidia_mode_pick(800, 600, 0, &e, 162000, 2, &t));
    KTEST_ASSERT(t.pixel_khz == 56250 && !t.hsync_pos && !t.vsync_pos);
    KTEST_ASSERT(nvidia_mode_pick(1024, 768, 0, &e, 162000, 2, &t));
    KTEST_ASSERT_EQ(t.pixel_khz, 75000u);                 // 70 Hz: 75 is too near the line limit
    KTEST_ASSERT(!nvidia_mode_pick(1024, 768, 75, &e, 162000, 2, &t));
    KTEST_ASSERT(nvidia_mode_pick(640, 480, 60, &e, 162000, 2, &t));
    KTEST_ASSERT_EQ(t.pixel_khz, 25175u);
    KTEST_ASSERT(nvidia_mode_pick(640, 480, 0, &e, 162000, 2, &t));
    KTEST_ASSERT_EQ(t.pixel_khz, 31500u);                 // 75 Hz
    KTEST_ASSERT(nvidia_mode_pick(640, 400, 70, &e, 162000, 2, &t));
    KTEST_ASSERT(!nvidia_mode_pick(1280, 1024, 0, &e, 162000, 2, &t));
    KTEST_ASSERT(!nvidia_mode_pick(640, 480, 61, &e, 162000, 2, &t));
    KTEST_ASSERT(!nvidia_mode_pick(1024, 768, 0, &e, 162000, 1, &t));   // one lane is 54 MHz
}
