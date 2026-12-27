// et4k16.c -- the Tseng Labs ET4000 (dos16.h's DOS16_VIDEO_ET4000): the VGA of vgacard16.c with a
// megabyte behind it, its own registers, and the 256-colour modes 2Eh (640x480), 30h (800x600) and
// 38h (1024x768) its BIOS sets -- what Windows 3.11's SVGA256.DRV and VDDSVGA.386 drive.
//
// ITS MEMORY IS vbe16.c's VIDEO MEMORY, ITS FIRST MEGABYTE, LINEAR -- and the four planes are that
// same memory interleaved: plane p's byte at offset o is byte o * 4 + p, as the chip lays it out. So
// the chained 256-colour picture and the unchained one (mode X, or SVGA256.DRV's BLTSPECIAL_TSENG,
// which turns chain-4 off to fill four pixels a byte by the map mask, or copy them by the latches) are
// one picture: line y at the display start * 4 + y * the CRTC's offset * 8, either way. 13h on this
// card is drawn from here too; the VGA's planes (vgacard16.c) keep the 16-colour and text modes'
// first 64 KiB a plane, and here are the rest, by 3CDh and 33h (et4k16_plane_cell()): WIN386 keeps its
// screen in the second, so a full-screen DOS box's text and font do not land on it.
//
// WINDOWS NEEDS SysVMIn2ndBank=FALSE in [386Enh], as its Setup writes for these modes: without it
// VDDSVGA.386 moves the system VM's screen to the second 256 KiB (CRTC 33h's bit 0) while the driver
// draws in the first.
//
// A000 REACHES IT THREE WAYS (vga.et.window): chained with one bank for reads and writes, plain memory
// -- vbe16.c maps that bank at A0000, so the program's stores run at full speed; chained with 3CDh's
// read bank not its write bank, or unchained, the CPU's mmio window, each byte through
// et4k16_mmio_rd()/_wr(). The window's slot is LIVE (cpu16.h): the driver switches between the three
// on every blit, and a window opened the ordinary way would drop every translated block each time.
//
// Detection is VDDSVGA.386's: 3BFh's bit 1 read back as 3D8h's bit 6 (the key), the attribute
// controller's 16h holding a bit, CRTC 37h's memory size. Nothing here is behind the key: a real
// ET4000 hides some of it until the key is turned, and DOSBox, too, leaves it all open.
#include "dos16.h"

#include <stdio.h>
#include <string.h>

#define WIN    (DOS16_GFX_SEG * 16u)
#define BANK   0x10000u
#define ET_MEM (1u << 20)                       // the card's megabyte: 16 banks of 64 KiB
#define BDA(o) (DOS16_BDA_SEG * 16u + (o))
#define FONT16_OFF 0xA000u                      // bios16.c's ROM 8x16 font, F000:A000

enum { W_NONE, W_PLAIN, W_SPLIT, W_PLANAR };     // vga.et.window: not the ET4000's; plain memory; the mmio window

static uint8_t *vmem(const struct dos16 *d) {
    uint32_t l = vbe16_lfb();
    return l ? d->mem + l : 0;
}

static unsigned rbank(const struct vga16 *v) { return v->et.bank >> 4; }
static unsigned wbank(const struct vga16 *v) { return v->et.bank & 15u; }

// --- the ports ---------------------------------------------------------------------------------

int et4k16_port_in(struct dos16 *d, uint16_t port, uint8_t *out) {
    struct vga16 *v = &d->vga;
    switch (port) {
    case 0x3BF: *out = v->et.herc; return 1;
    case 0x3B8: case 0x3D8: *out = (uint8_t)((v->et.mode_ctl & ~0x40) | (v->et.herc & 0x02) << 5); return 1;
    case 0x3CD: *out = v->et.bank; return 1;
    case 0x3C1:
        if ((v->attr_i & 0x1F) != 0x16) return 0;
        *out = v->et.attr16;
        return 1;
    case 0x3C5:
        if (v->seq_i < 6) return 0;
        *out = v->seq_i == 6 ? v->et.seq6 : v->et.seq7;
        return 1;
    case 0x3B5: case 0x3D5:
        if ((v->crtc_i & 0xF0) != 0x30) return 0;
        *out = v->et.crtc[v->crtc_i & 15];
        return 1;
    default: return 0;
    }
}

int et4k16_port_out(struct dos16 *d, uint16_t port, uint8_t val) {
    struct vga16 *v = &d->vga;
    switch (port) {
    case 0x3BF: v->et.herc = val; return 1;
    case 0x3B8: case 0x3D8: v->et.mode_ctl = val; return 1;
    case 0x3CD:
        v->et.bank = val;
        if (et4k16_owns(d)) et4k16_window(d);
        return 1;
    case 0x3C0:
        if (!v->attr_data || (v->attr_i & 0x1F) != 0x16) return 0;
        v->et.attr16 = val;
        v->attr_data = 0;
        return 1;
    case 0x3C5:
        if (v->seq_i < 6) return 0;
        if (v->seq_i == 6) v->et.seq6 = val;
        else v->et.seq7 = val;
        return 1;
    case 0x3B5: case 0x3D5:
        if ((v->crtc_i & 0xF0) != 0x30) return 0;
        if (v->crtc_i == 0x33) vga16_start_hi(d, val & 3);   // the start's bits 16-17, latched with 0Ch and 0Dh
        v->et.crtc[v->crtc_i & 15] = val;
        return 1;
    default: return 0;
    }
}

// --- A000 ------------------------------------------------------------------------------------------

int et4k16_owns(const struct dos16 *d) {
    const struct vga16 *v = &d->vga;
    return d->video == DOS16_VIDEO_ET4000 && vbe16_lfb() && !d->vbe.mode && (v->gc[6] & 1) && (v->attr[0x10] & 0x40);
}

void et4k16_window(struct dos16 *d) {
    struct vga16 *v = &d->vga;
    v->et.window = !(v->seq[4] & 0x08) ? W_PLANAR : rbank(v) != wbank(v) ? W_SPLIT : W_PLAIN;
    // The write bank under the window either way: the C side's pointers (a file read into A000) reach
    // the arena, not the window, and land where the program's stores would.
    vbe16_bank(d, (uint8_t)wbank(v));
    cpu16_mmio_live(&d->cpu, CPU16_MMIO_VGA, 1);
    cpu16_set_mmio(&d->cpu, CPU16_MMIO_VGA, WIN, v->et.window == W_PLAIN ? 0 : BANK);
}

// Unchained: offset o of the window is plane offset bank * 64 KiB + o, its four planes four bytes.
static uint8_t *cell(const struct dos16 *d, unsigned bank, uint32_t o) {
    return vmem(d) + ((bank * BANK + o) * 4u & (ET_MEM - 1));
}

uint8_t *et4k16_plane_cell(const struct dos16 *d, unsigned bank, uint32_t off) {
    return d->video == DOS16_VIDEO_ET4000 && bank & 3 && vbe16_lfb() ? cell(d, bank & 3, off) : 0;
}

uint32_t et4k16_mmio_rd(struct dos16 *d, uint32_t off, unsigned size) {
    struct vga16 *v = &d->vga;
    uint32_t r = 0;
    for (unsigned i = 0; i < size; i++) {
        uint32_t o = (off + i) & (BANK - 1);
        uint8_t b = v->et.window == W_PLANAR ? vga16_cell_read(v, cell(d, rbank(v), o), 1)
                                             : vmem(d)[rbank(v) * BANK + o];
        r |= (uint32_t)b << 8 * i;
    }
    return r;
}

void et4k16_mmio_wr(struct dos16 *d, uint32_t off, uint32_t val, unsigned size) {
    struct vga16 *v = &d->vga;
    for (unsigned i = 0; i < size; i++) {
        uint32_t o = (off + i) & (BANK - 1);
        uint8_t b = (uint8_t)(val >> 8 * i);
        if (v->et.window == W_PLANAR) vga16_cell_write(v, cell(d, wbank(v), o), 1, b);
        else vmem(d)[wbank(v) * BANK + o] = b;
    }
}

// --- the picture -----------------------------------------------------------------------------------

// How the CRTC scans video memory: the VGA's registers with the ET4000's overflow bits -- 33h the
// display start's bits 16-17, 35h the vertical counts' bit 10, 3Fh the offset's bit 8.
struct scan {
    unsigned w, h, pitch, lc_row, pan;
    uint32_t start;
};

static void scan_of(const struct dos16 *d, struct scan *sc) {
    const struct vga16 *v = &d->vga;
    const uint8_t *c = v->crtc, *x = v->et.crtc;
    unsigned vde = c[0x12] | (c[7] & 0x02) << 7 | (c[7] & 0x40) << 3 | (x[5] & 0x02) << 9;
    unsigned lc = c[0x18] | (c[7] & 0x10) << 4 | (c[9] & 0x40) << 3 | (x[5] & 0x10) << 6;
    unsigned rep = ((c[9] & 0x1F) + 1u) * (c[9] & 0x80 ? 2u : 1u);
    unsigned start, pan;
    vga16_shown(d, &start, &pan);
    sc->w = (c[1] + 1u) * 4u;
    sc->h = (vde + 1u) / rep;
    if (!sc->h) sc->h = 1;
    if (sc->w * sc->h > DOS16_GFX_MAX) sc->h = DOS16_GFX_MAX / sc->w;
    sc->lc_row = (lc + rep) / rep;
    sc->pitch = (c[0x13] | (x[0x0F] & 0x80u) << 1) * 8u;
    sc->start = start * 4u;                     // 33h's bits 16-17 in it (vga16_start_hi())
    sc->pan = (pan >> 1) & 3;
}

// Where line y's first pixel is: from the display start, or below a split from memory's start.
static uint32_t line_at(const struct scan *sc, unsigned y) {
    return y >= sc->lc_row ? (y - sc->lc_row) * sc->pitch : sc->start + y * sc->pitch + sc->pan;
}

void et4k16_snapshot(const struct dos16 *d, struct dos16_screen *s) {
    struct scan sc;
    scan_of(d, &sc);
    const uint8_t *m = vmem(d);
    for (unsigned y = 0; y < sc.h; y++) {
        uint8_t *o = s->idx + y * sc.w;
        uint32_t at = line_at(&sc, y) & (ET_MEM - 1);
        if (at + sc.w <= ET_MEM) memcpy(o, m + at, sc.w);
        else for (unsigned x = 0; x < sc.w; x++) o[x] = m[(at + x) & (ET_MEM - 1)];   // wrapping, as the counter does
    }
    s->w = (uint16_t)sc.w;
    s->h = (uint16_t)sc.h;
    s->colours = 256;
    snprintf(s->card, sizeof s->card, "%s", sc.w > 400 ? "ET4000" : "VGA");   // 13h and mode X are the VGA's
}

unsigned et4k16_raw_get(const struct dos16 *d, unsigned x, unsigned y) {
    struct scan sc;
    scan_of(d, &sc);
    return x < sc.w && y < sc.h ? vmem(d)[(line_at(&sc, y) + x) & (ET_MEM - 1)] : 0;
}

// The BIOS's pixels: from memory's start, as its page 0.
void et4k16_pixel_put(struct dos16 *d, unsigned x, unsigned y, uint8_t colour) {
    struct scan sc;
    scan_of(d, &sc);
    if (x < sc.w && y < sc.h) vmem(d)[(y * sc.pitch + x) & (ET_MEM - 1)] = colour;
}

uint8_t et4k16_pixel_get(const struct dos16 *d, unsigned x, unsigned y) {
    struct scan sc;
    scan_of(d, &sc);
    return x < sc.w && y < sc.h ? vmem(d)[(y * sc.pitch + x) & (ET_MEM - 1)] : 0;
}

// --- the BIOS's modes ------------------------------------------------------------------------------

// 13h's sequencer, attribute controller and DAC, and these CRTC values: horizontal counts in 4-pixel
// characters, as the ET4000 runs its 256-colour modes; 35h and 3Fh the overflow bits past the VGA's.
static const struct etmode {
    uint8_t mode, misc;
    uint16_t w, h;
    uint8_t crtc[25], x35, x3f;
} g_modes[] = {
    { 0x2E, 0xE3, 640, 480,
      { 0xC3, 0x9F, 0xA1, 0x85, 0xA9, 0x01, 0x0B, 0x3E, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xEA, 0x8C, 0xDF, 0x50, 0x40, 0xE7, 0x04, 0xA3, 0xFF }, 0x00, 0x00 },
    { 0x30, 0xEF, 800, 600,
      { 0x03, 0xC7, 0xC8, 0x86, 0xD0, 0x08, 0x72, 0xF0, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x59, 0x8C, 0x57, 0x64, 0x40, 0x58, 0x71, 0xA3, 0xFF }, 0x00, 0x01 },
    { 0x38, 0xEF, 1024, 768,
      { 0x4B, 0xFF, 0x00, 0x83, 0x08, 0x10, 0x24, 0xFD, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x02, 0x88, 0xFF, 0x80, 0x40, 0x00, 0x24, 0xA3, 0xFF }, 0x00, 0x15 },
};

int et4k16_mode_size(uint8_t mode, unsigned *w, unsigned *h) {
    for (unsigned i = 0; i < sizeof g_modes / sizeof g_modes[0]; i++)
        if (g_modes[i].mode == mode) {
            *w = g_modes[i].w;
            *h = g_modes[i].h;
            return 1;
        }
    return 0;
}

static void wr16(struct dos16 *d, uint32_t a, uint16_t v) { dos16_wr16(d, a, v); }   // the BIOS's: through the page tables

static const struct etmode *mode_of(uint8_t mode) {
    for (unsigned i = 0; i < sizeof g_modes / sizeof g_modes[0]; i++)
        if (g_modes[i].mode == mode) return &g_modes[i];
    return 0;
}

void et4k16_mode_regs(struct vga16 *v, uint8_t mode) {
    const struct etmode *m = mode_of(mode);
    if (!m) return;
    v->misc = m->misc;
    memcpy(v->crtc, m->crtc, sizeof m->crtc);
    v->et.crtc[0x05] = m->x35;
    v->et.crtc[0x0F] = m->x3f;
}

int et4k16_set_mode(struct dos16 *d, uint8_t mode, int clear) {
    const struct etmode *m = mode_of(mode);
    uint8_t *vm = m ? vbe16_vram(d) : 0;
    if (!vm || vga16_set_mode(d, 0x13, clear) < 0) return -1;
    et4k16_mode_regs(&d->vga, mode);
    vga16_settle(d);
    if (clear) memset(vm, 0, ET_MEM);
    // The BDA: the mode, and the BIOS's TTY in 8x16 cells across the screen.
    dos16_wr8(d, BDA(0x49), mode);
    wr16(d, BDA(0x4A), (uint16_t)(m->w / 8));
    wr16(d, BDA(0x4C), 0);
    dos16_wr8(d, BDA(0x84), (uint8_t)(m->h / 16 - 1));
    wr16(d, BDA(0x85), 16);
    wr16(d, 0x43 * 4, FONT16_OFF);
    wr16(d, 0x43 * 4 + 2, DOS16_BIOS_SEG);
    mouse16_mode(d);
    return 0;
}

unsigned et4k16_mode_writes(const struct vga16 *v, uint8_t *out, unsigned cap) {
    unsigned n = 0;
#define PUT(port, val) do { if (n < cap) { out[n * 3] = (uint8_t)(port); out[n * 3 + 1] = (uint8_t)((port) >> 8); \
                                           out[n * 3 + 2] = (uint8_t)(val); n++; } } while (0)
    uint16_t crtc = v->misc & 1 ? 0x3D4 : 0x3B4;
    PUT(0x3BF, 0x03);                                       // the key turned
    PUT(crtc + 4, 0xA0);
    static const uint8_t ext[] = { 0x03, 0x04, 0x05, 0x0F };   // 33h-35h, 3Fh
    for (unsigned i = 0; i < sizeof ext; i++) { PUT(crtc, 0x30 | ext[i]); PUT(crtc + 1, v->et.crtc[ext[i]]); }
    PUT(0x3CD, v->et.bank);
    PUT(0x8000 | (crtc + 6), 0);                            // the flip-flop to the index, then 16h
    PUT(0x3C0, 0x16);
    PUT(0x3C0, v->et.attr16);
#undef PUT
    return n;
}
