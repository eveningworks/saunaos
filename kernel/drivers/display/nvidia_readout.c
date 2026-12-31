// The screen timing of an NVIDIA GM20x (Maxwell 2: the GTX 970 is a
// GM204) as its firmware left it, read and logged on demand -- the facts
// a modeset starts from. nvidia_display.c drives the picture; this never
// touches it.
//
// Three steps, `kernel.nvidia_read`'s words:
//   state   -- reads alone: each head's timing and measured refresh, the
//              outputs, the DisplayPort channels with something plugged in;
//   monitor -- one AUX transaction after another on those channels: the
//              adapter's DPCD and the monitor's EDID. This WRITES the
//              AUX engine's registers, never the display engine's;
//   bios    -- the video BIOS image into NVIDIA_VBIOS_PATH, and the
//              registers a mode change goes through. Its one write lets
//              the ROM chip be read, and is put back after.
//
// Offsets and fields are nouveau's (nvkm/engine/disp/gf119.c, gm200.c,
// subdev/i2c/auxgm200.c; MIT, Red Hat Inc.; LICENSE, "Adapted code").
//
// THE INVARIANT: every wait is bounded by the clock, and a register file
// that answers all ones (a card off the bus) ends the readout.
#include "display.h"
#include "nvidia_readout.h"
#include "nvidia_internal.h"
#include "edid.h"
#include "pci.h"
#include "pci_internal.h" // pci_bar_mem_addr, pci_bar_mem_size
#include "paging.h"
#include "clocksource.h"
#include "klog.h"
#include "kfmt.h"
#include "string.h"
#include "fs.h"
#include "kmutex.h"
#include "ktest.h"

// driver-none: a readout; nvidia_display.c is the driver

#define NV_VENDOR     0x10DE
#define NV_PMC_BOOT_0 0x000000          // bits 20-28: the chip, 0x124 for GM204
#define NV_DISP_UNITS 0x612004          // bits 0-3 heads, 8-15 SORs
#define HEAD(r, h)    (0x640000 + (r) + (h) * 0x300)   // the core channel's ARMED state
#define HEAD_VLINE(h) (0x616340 + (h) * 0x800)         // the line being sent now
#define SOR_CTRL(s)   (0x640200 + (s) * 0x20)
#define DAC_CTRL(d)   (0x640180 + (d) * 0x20)

#define AUX_CHANNELS 8
#define AUX(r, ch)    (0x00d900 + (r) + (ch) * 0x50)
#define AUX_WDATA     0x30
#define AUX_RDATA     0x40
#define AUX_ADDR      0x50
#define AUX_CTRL      0x54
#define AUX_STAT      0x58
#define AUX_AUTODPCD  0x68
#define AUX_PAD_MODE  0x70          // the pins as AUX or as I2C
#define AUX_PAD_POWER 0x7c          // bit 0: powered down, as the firmware leaves them
#define AUX_STAT_SINK (1u << 28)
#define AUX_I2C_WRITE 0
#define AUX_I2C_READ  1
#define AUX_MOT       4
#define AUX_DPCD_READ 9
#define AUX_CHUNK     16
#define AUX_WAIT_US   5000
#define DDC_ADDR      0x50

static volatile uint8_t *g_regs;

uint32_t nv_rd(uint32_t off) { return *(volatile uint32_t *)(g_regs + off); }
void nv_wr(uint32_t off, uint32_t v) { *(volatile uint32_t *)(g_regs + off) = v; }
#define rd nv_rd
#define wr nv_wr
static void mask(uint32_t off, uint32_t clear, uint32_t set) { wr(off, (rd(off) & ~clear) | set); }

int nvidia_readout_is_gm20x(uint32_t boot0) {
    uint32_t chip = (boot0 >> 20) & 0x1FF;
    return chip == 0x120 || chip == 0x124 || chip == 0x126;
}

static const struct pci_device *card(void) {
    for (int i = 0; i < pci_device_count(); i++) {
        const struct pci_device *p = pci_device_at(i);
        if (p && p->vendor_id == NV_VENDOR && p->class_code == 0x03) return p;
    }
    return 0;
}

// The register file mapped and a chip these offsets are for; 0 if not.
int nv_attach(void) {
    if (g_regs) return 1;
    const struct pci_device *p = card();
    if (!p || pci_bar_is_io(p->bar[0]) || pci_bar_mem_size(p, 0) < 0x1000000) return 0;
    g_regs = (volatile uint8_t *)paging_map_device(pci_bar_mem_addr(p, 0), pci_bar_mem_size(p, 0));
    if (!g_regs) return 0;
    if (nvidia_readout_is_gm20x(rd(NV_PMC_BOOT_0))) return 1;
    klog_printf("nvidia: chip id %#x is not a GM20x -- not read\n", rd(NV_PMC_BOOT_0));
    g_regs = 0;   // the mapping stays: paging_map_device() has no undo
    return 0;
}

// Is this where the CPU sees the card's memory begin (BAR 1)?
int nv_is_vram_start(uint64_t addr) { return addr == pci_bar_mem_addr(card(), 1); }

// Is something plugged into this AUX channel? A channel the chip lacks
// answers 0xbadfXXXX, whose bits would say yes.
int nvidia_readout_aux_sink(uint32_t status) {
    return (status & AUX_STAT_SINK) && (status >> 16) != 0xBADF;
}

int nvidia_readout_present(void) { return card() != 0; }

// The refresh as the screen shows it, in millihertz: the time between
// wraps of the line counter. Independent of every other register here.
static uint32_t measured_mhz(int h) {
    uint64_t t0 = clocksource_now_ns(), first = 0, last = 0;
    uint32_t prev = rd(HEAD_VLINE(h)) & 0xFFFF;
    int wraps = 0;
    while (wraps < 7) {
        uint64_t now = clocksource_now_ns();
        if (now - t0 > 200000000ull) break;   // ~10 frames at the slowest rate a monitor takes
        uint32_t line = rd(HEAD_VLINE(h)) & 0xFFFF;
        if (line < prev) {
            if (!wraps++) first = now;
            last = now;
        }
        prev = line;
    }
    return wraps > 1 ? (uint32_t)((uint64_t)(wraps - 1) * 1000000000000ull / (last - first)) : 0;
}

static void log_head(int h) {
    uint32_t total = rd(HEAD(0x414, h)), hz = rd(HEAD(0x450, h));
    if (!total || !hz) return;   // a head that is off holds a placeholder timing
    uint32_t sync_end = rd(HEAD(0x418, h)), blank_end = rd(HEAD(0x41c, h)), blank_start = rd(HEAD(0x420, h));
    uint32_t ht = total & 0xFFFF, vt = total >> 16;
    uint32_t mhz = ht && vt ? (uint32_t)((uint64_t)hz * 1000 / ((uint64_t)ht * vt)) : 0;
    klog_printf("nvidia: head %d: %ux%u, total %ux%u, sync end %u,%u, blank end %u,%u start %u,%u\n", h,
                (blank_start & 0xFFFF) - (blank_end & 0xFFFF), (blank_start >> 16) - (blank_end >> 16),
                ht, vt, sync_end & 0xFFFF, sync_end >> 16, blank_end & 0xFFFF, blank_end >> 16,
                blank_start & 0xFFFF, blank_start >> 16);
    uint32_t seen = measured_mhz(h);
    klog_printf("nvidia: head %d: pixel clock %u Hz, so %u.%03u Hz; measured %u.%03u Hz; control %#x\n", h,
                hz, mhz / 1000, mhz % 1000, seen / 1000, seen % 1000, rd(HEAD(0x404, h)));
}

int nvidia_readout_state(void) {
    if (!nv_attach()) return 0;
    uint32_t units = rd(NV_DISP_UNITS);
    klog_printf("nvidia: chip %#x, display units %#x\n", rd(NV_PMC_BOOT_0), units);
    if (units == 0xFFFFFFFFu) return 0;
    for (int h = 0; h < 4; h++)
        if (units & (1u << h)) log_head(h);
    static const char *const PROTO[16] = { "LVDS", "TMDS A", "TMDS B", 0, 0, "TMDS dual", 0, 0, "DP A", "DP B" };
    for (int s = 0; s < 8; s++) {
        uint32_t c = units & (0x100u << s) ? rd(SOR_CTRL(s)) : 0;
        if (c & 0xF)
            klog_printf("nvidia: output SOR %d: heads %#x, %s (%#x)\n", s, c & 0xF,
                        PROTO[(c >> 8) & 0xF] ? PROTO[(c >> 8) & 0xF] : "unknown protocol", c);
    }
    for (int d = 0; d < 4; d++)
        if (rd(DAC_CTRL(d)) & 0xF) klog_printf("nvidia: output DAC %d: %#x\n", d, rd(DAC_CTRL(d)));
    for (int ch = 0; ch < AUX_CHANNELS; ch++) {
        uint32_t st = rd(AUX(AUX_STAT, ch));
        if (nvidia_readout_aux_sink(st))
            klog_printf("nvidia: AUX %d: something is plugged in (status %#x, control %#x, pins %#x power %#x auto %#x)\n",
                        ch, st, rd(AUX(AUX_CTRL, ch)), rd(AUX(AUX_PAD_MODE, ch)), rd(AUX(AUX_PAD_POWER, ch)),
                        rd(AUX(AUX_AUTODPCD, ch)));
    }
    return 1;
}

// --- the AUX channel -------------------------------------------------------

static int wait_ctrl(int ch, uint32_t bits, uint32_t want, uint32_t us) {
    uint64_t end = clocksource_now_ns() + (uint64_t)us * 1000;
    while ((rd(AUX(AUX_CTRL, ch)) & bits) != want)
        if (clocksource_now_ns() > end) return 0;
    return 1;
}

// One request with its retries: `len` bytes (0: the address alone) read
// into `buf`, or written from it. The bytes moved, or -1.
static int aux_xfer(int ch, int type, uint32_t addr, uint8_t *buf, int len) {
    int got = -1, attempt = 0;
    uint32_t st = 0;
    if (!wait_ctrl(ch, 0x07010000, 0, 1000)) return -1;         // somebody else's request
    mask(AUX(AUX_CTRL, ch), 0x00700000, 0x00100000);            // ask for the channel...
    if (!wait_ctrl(ch, 0x07000000, 0x01000000, 1000)) goto out; // ...and be given it
    uint32_t word[AUX_CHUNK / 4] = { 0 };
    if (!(type & 1)) {
        k_memcpy(word, buf, (size_t)len);
        for (int i = 0; i < AUX_CHUNK / 4; i++) wr(AUX(AUX_WDATA + 4 * (uint32_t)i, ch), word[i]);
    }
    uint32_t ctrl = (rd(AUX(AUX_CTRL, ch)) & ~0x8001F1FFu) | (uint32_t)type << 12 |
                    (len ? (uint32_t)(len - 1) : 0x100u);
    wr(AUX(AUX_ADDR, ch), addr);
    for (; attempt < 16; attempt++) {
        if (attempt) clocksource_delay_ms(1);
        wr(AUX(AUX_CTRL, ch), 0x80000000u | ctrl);
        wr(AUX(AUX_CTRL, ch), ctrl);
        wr(AUX(AUX_CTRL, ch), 0x00010000u | ctrl);
        // A DisplayPort-to-VGA adapter busy with its slow side can take longer
        // than the 2 ms nouveau gives it, now and then: asked again, not given up.
        if (!wait_ctrl(ch, 0x00010000, 0, AUX_WAIT_US)) { st = 0; continue; }
        st = rd(AUX(AUX_STAT, ch));
        wr(AUX(AUX_STAT, ch), st);                              // its bits clear by writing them
        uint32_t reply = (st >> 16) & 0xF;
        if (reply == 8 || reply == 2 || (st & 0x00000F00)) continue;   // DEFER, or no clean answer
        if (reply) break;                                       // NACK
        got = type & 1 ? (int)(st & 0x1F) : len;
        if (got > len) got = len;
        break;
    }
    if (got > 0 && (type & 1)) {
        for (int i = 0; i < AUX_CHUNK / 4; i++) word[i] = rd(AUX(AUX_RDATA + 4 * (uint32_t)i, ch));
        k_memcpy(buf, word, (size_t)got);
    }
out:
    if (got < 0)
        klog_printf("nvidia: AUX %d: request %d at %#x failed after %d tries: status %#x, control %#x\n", ch, type,
                    addr, attempt, st, rd(AUX(AUX_CTRL, ch)));
    mask(AUX(AUX_CTRL, ch), 0x00710000, 0);                     // give it back
    return got;
}

static int read_edid_once(int ch, uint8_t *out) {
    uint8_t off = 0;
    int pos = 0;
    if (aux_xfer(ch, AUX_I2C_WRITE | AUX_MOT, DDC_ADDR, &off, 1) != 1) return 0;
    while (pos < EDID_BLOCK) {
        int n = aux_xfer(ch, AUX_I2C_READ | AUX_MOT, DDC_ADDR, out + pos, AUX_CHUNK);
        if (n <= 0) break;
        pos += n;
    }
    aux_xfer(ch, AUX_I2C_READ, DDC_ADDR, 0, 0);                 // the stop, whatever happened
    return pos;
}

// A whole block or another try: no mode is set without the monitor's limits.
#define EDID_TRIES 3
static int read_edid(int ch, uint8_t *out) {
    struct display_edid e;
    int n = 0;
    for (int i = 0; i < EDID_TRIES; i++) {
        if (i) clocksource_delay_ms(20);
        n = read_edid_once(ch, out);
        if (edid_parse(out, n, &e)) {
            if (i) klog_printf("nvidia: AUX %d: the EDID came at try %d\n", ch, i + 1);
            break;
        }
    }
    return n;
}

// What each channel's monitor last said, kept when it later misses a read;
// and the channel whose monitor is on the screen this drives, or -1.
static struct { int good; struct display_edid e; uint8_t raw[EDID_BLOCK]; } g_mon[AUX_CHANNELS];
static int g_ours = -1;
static struct kmutex g_lock;

void nv_lock(void) { kmutex_lock(&g_lock); }
void nv_unlock(void) { kmutex_unlock(&g_lock); }

int nv_monitor_choose(int (*is_ours)(const struct display_edid *)) {
    g_ours = -1;
    for (int ch = 0; ch < AUX_CHANNELS; ch++) {
        if (!g_mon[ch].good || !is_ours(&g_mon[ch].e)) continue;
        if (g_ours >= 0) {   // two alike: which is ours cannot be said, nor whose limits hold
            klog_printf("nvidia: AUX %d and %d both show this mode -- neither is taken\n", g_ours, ch);
            g_ours = -1;
            return 0;
        }
        g_ours = ch;
    }
    return g_ours >= 0;
}

const struct display_edid *nv_monitor(void) { return g_ours >= 0 ? &g_mon[g_ours].e : 0; }

int nv_monitor_raw(uint8_t *out, int cap) {
    int n = cap < EDID_BLOCK ? cap : EDID_BLOCK;
    if (g_ours < 0 || n <= 0) return 0;
    k_memcpy(out, g_mon[g_ours].raw, (size_t)n);
    return n;
}

// One channel asked; 1 when its monitor gave a usable EDID just now.
static int ask(int ch) {
    if (!nvidia_readout_aux_sink(rd(AUX(AUX_STAT, ch)))) return 0;
    uint32_t autodpcd = rd(AUX(AUX_AUTODPCD, ch)), power = rd(AUX(AUX_PAD_POWER, ch));
    wr(AUX(AUX_AUTODPCD, ch), autodpcd & ~0x00010000u);     // the card's own polling, held off
    wr(AUX(AUX_PAD_POWER, ch), power & ~1u);                // a request on dead pins never ends
    uint8_t d[AUX_CHUNK] = { 0 }, link[AUX_CHUNK] = { 0 }, port[AUX_CHUNK] = { 0 };
    static uint8_t raw[EDID_BLOCK + AUX_CHUNK];
    k_memset(raw, 0, sizeof raw);
    int n = aux_xfer(ch, AUX_DPCD_READ, 0x000, d, AUX_CHUNK);
    int l = aux_xfer(ch, AUX_DPCD_READ, 0x100, link, 2);
    int p = aux_xfer(ch, AUX_DPCD_READ, 0x080, port, 4);
    int e = read_edid(ch, raw);
    wr(AUX(AUX_PAD_POWER, ch), power);
    wr(AUX(AUX_AUTODPCD, ch), autodpcd);
    klog_printf("nvidia: AUX %d: DPCD %d bytes: rev %d.%d, max rate %#x lanes %d, downstream %#x\n", ch, n,
                d[0] >> 4, d[0] & 0xF, d[1], d[2] & 0x1F, d[5]);
    klog_printf("nvidia: AUX %d: link (%d) rate %#x lanes %d; port (%d) %02x %02x %02x %02x\n", ch, l,
                link[0], link[1] & 0x1F, p, port[0], port[1], port[2], port[3]);
    struct display_edid ed;
    if (!edid_parse(raw, e, &ed)) {
        klog_printf("nvidia: AUX %d: no usable EDID (%d bytes, header %02x %02x)\n", ch, e, raw[0], raw[1]);
        return 0;
    }
    display_log_edid(&ed);
    k_memcpy(&g_mon[ch].e, &ed, sizeof ed);   // a struct assignment would call memcpy()
    k_memcpy(g_mon[ch].raw, raw, sizeof g_mon[ch].raw);
    g_mon[ch].good = 1;
    return 1;
}

int nv_monitor_ask(void) { return g_ours >= 0 && ask(g_ours); }

int nvidia_readout_monitor(void) {
    if (!nv_attach() || rd(NV_DISP_UNITS) == 0xFFFFFFFFu) return 0;
    int found = 0;
    nv_lock();
    for (int ch = 0; ch < AUX_CHANNELS; ch++) found += ask(ch);
    nv_unlock();
    return found > 0;
}

// --- the video BIOS --------------------------------------------------------

#define NV_PROM        0x300000        // the ROM chip, once it is not shadowed
#define NV_PCI_ROM     0x088050        // PCI config 50h: bit 0 shadows it
#define VBIOS_BYTES    0x80000         // the chip, whole: its images are found on the host

// From the ROM chip: a UEFI start leaves no copy in the card's memory.
static int save_vbios(void) {
    static uint32_t page[1024];
    uint32_t shadow = rd(NV_PCI_ROM), first = 0;
    int ok = fs_write(NVIDIA_VBIOS_PATH, "", 0);
    wr(NV_PCI_ROM, shadow & ~1u);
    for (uint32_t off = 0; ok && off < VBIOS_BYTES; off += sizeof page) {
        for (uint32_t i = 0; i < sizeof page / 4; i++) page[i] = rd(NV_PROM + off + i * 4);
        if (!off) first = page[0];
        ok = fs_write_range(NVIDIA_VBIOS_PATH, off, page, sizeof page);
    }
    wr(NV_PCI_ROM, shadow);
    klog_printf("nvidia: video BIOS (first word %#x): %s\n", first, ok ? NVIDIA_VBIOS_PATH : "could not be written");
    return ok;
}

int nvidia_readout_bios(void) {
    if (!nv_attach() || rd(NV_DISP_UNITS) == 0xFFFFFFFFu) return 0;
    // What a mode change reads or writes for head 0 and SOR 1 (nouveau).
    static const struct { uint32_t reg; const char *what; } REGS[] = {
        { 0x610490, "core channel" }, { 0x610494, "core push" }, { 0x640000, "core put" }, { 0x640004, "core get" },
        { 0x610010, "instance" }, { 0x610088, "intr" }, { 0x6100ac, "intr super" }, { 0x6100b0, "intr mask" },
        { 0x6101d0, "super" }, { 0x6101d4, "head super" }, { 0x6194e8, "vbios owner" }, { 0x612200, "head clock" },
        { 0x614100, "vpll-40" }, { 0x614140, "vpll+00" }, { 0x614144, "vpll+04" }, { 0x614148, "vpll+08" },
        { 0x61414c, "vpll+0c" }, { 0x614150, "vpll+10" }, { 0x614154, "vpll+14" }, { 0x612b00, "sor clock" },
        { 0x612308, "route 0" }, { 0x612388, "route 1" }, { 0x612408, "route 2" }, { 0x612488, "route 3" },
        { 0x612508, "route 4" }, { 0x612588, "route 5" }, { 0x612608, "route 6" }, { 0x612688, "route 7" },
        { 0x61c90c, "dp A" }, { 0x61c98c, "dp B" }, { 0x61c910, "dp pattern" }, { 0x616610, "dp watermark" },
        { 0x616620, "dp hblank" }, { 0x616624, "dp vblank" }, { 0x640460, "fb offset" }, { 0x640468, "fb size" },
        { 0x64046c, "fb storage" }, { 0x640470, "fb format" }, { 0x640474, "fb dma" }, { 0x6404b8, "view in" },
        { 0x6404c0, "view out" }, { 0x640424, "blank2" }, { 0x640454, "clock conf" }, { 0x640458, "clock max" },
    };
    for (unsigned i = 0; i < sizeof REGS / sizeof REGS[0]; i++)
        klog_printf("nvidia: %06x %08x %s\n", REGS[i].reg, rd(REGS[i].reg), REGS[i].what);
    return save_vbios();
}

KTEST("nvidia", "only a GM20x is read, and a card off the bus is none") {
    KTEST_ASSERT(nvidia_readout_is_gm20x(0x124000A1u));    // the GTX 970's GM204
    KTEST_ASSERT(!nvidia_readout_is_gm20x(0x134000A1u));   // Pascal: other registers
    KTEST_ASSERT(!nvidia_readout_is_gm20x(0xFFFFFFFFu));
    KTEST_ASSERT(!nvidia_readout_is_gm20x(0));
}

KTEST("nvidia", "an AUX channel the chip lacks has nothing plugged in") {
    KTEST_ASSERT(nvidia_readout_aux_sink(0x10000000u));
    KTEST_ASSERT(!nvidia_readout_aux_sink(0));
    KTEST_ASSERT(!nvidia_readout_aux_sink(0xBADF5040u));   // the GTX 970's channel 7
}
