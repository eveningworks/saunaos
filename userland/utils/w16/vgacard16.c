// vgacard16.c -- the VGA a DOS program programs (dos16.h): the sequencer,
// graphics controller, CRTC, attribute controller and DAC behind their
// ports, the four planes behind the latches, and the modes IBM's VGA BIOS
// sets (bios16.c's INT 10h asks for them here).
//
// CHAINED MODES ARE PLAIN MEMORY (dos16.h's struct vga16): text and CGA
// modes at B800 and mode 13h at A000 are arena bytes the program writes
// at full speed and the snapshot reads. A PLANAR mode -- EGA's 16 colours,
// or mode 13h with chain-4 turned off (mode X) -- makes A000's window the
// CPU's mmio window (cpu16.h), and each byte goes through the write modes,
// the logical function, the bit mask and the map mask, or the read modes,
// as the chip's data path does. QEMU's vga.c draws the same line.
//
// THE PICTURE IS READ ONCE A FRAME, FROM THE REGISTERS AS THEY STAND: its
// size from the CRTC's display end and scan doubling, its lines from the
// offset, start address and line compare, its colours through the
// attribute controller and the DAC. So a program that tweaks a mode
// (320x240 mode X, a split screen, page flipping, palette fades) is drawn
// as it set it up -- but a change in the middle of a frame shows whole on
// the next (the maintainer's pick: not line by line).
#include "dos16.h"

#include <stdio.h>
#include <string.h>

#define WIN  (DOS16_GFX_SEG * 16u)      // A0000: the graphics window, a 64 KiB plane each
#define TEXT (DOS16_TEXT_SEG * 16u)     // B8000: text and CGA memory, 32 KiB
#define BDA(o) (DOS16_BDA_SEG * 16u + (o))

// Where bios16.c put the ROM fonts (F000:xxxx), so a mode set can point INT 43h at the right one.
#define FONT16_OFF 0xA000u
#define FONT14_OFF 0xB000u
#define FONT8_OFF  0xC000u

// --- the modes -------------------------------------------------------------------

enum { DAC_CGA, DAC_EGA, DAC_VGA };     // the 64-colour 200-line table, the 64-colour EGA one, the 256

// A BIOS mode as IBM's VGA BIOS programs it (its parameter table), and what the BDA says of it.
struct vmode {
    uint8_t mode, misc, seq[4], crtc[25], attr[21], gc[9];
    uint8_t dac, cols, rows, char_h, cga_mode, cga_pal;
    uint16_t page;
};

#define TEXT_ATTR  { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, \
                     0x0C, 0x00, 0x0F, 0x08, 0x00 }
#define EGA_ATTR   { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, \
                     0x01, 0x00, 0x0F, 0x00, 0x00 }
#define LOW_ATTR   { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, \
                     0x01, 0x00, 0x0F, 0x00, 0x00 }
#define CRTC_40    { 0x2D, 0x27, 0x28, 0x90, 0x2B, 0xA0, 0xBF, 0x1F, 0x00, 0x4F, 0x0D, 0x0E, 0x00, 0x00, 0x00, 0x00, \
                     0x9C, 0x8E, 0x8F, 0x14, 0x1F, 0x96, 0xB9, 0xA3, 0xFF }
#define CRTC_80    { 0x5F, 0x4F, 0x50, 0x82, 0x55, 0x81, 0xBF, 0x1F, 0x00, 0x4F, 0x0D, 0x0E, 0x00, 0x00, 0x00, 0x00, \
                     0x9C, 0x8E, 0x8F, 0x28, 0x1F, 0x96, 0xB9, 0xA3, 0xFF }
#define CRTC_480   { 0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0x0B, 0x3E, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, \
                     0xEA, 0x8C, 0xDF, 0x28, 0x00, 0xE7, 0x04, 0xE3, 0xFF }
#define TEXT_GC    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0E, 0x00, 0xFF }
#define PLANAR_GC  { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0F, 0xFF }

static const struct vmode g_modes[] = {
    { 0x01, 0x67, { 0x08, 0x03, 0x00, 0x02 }, CRTC_40, TEXT_ATTR, TEXT_GC, DAC_EGA, 40, 25, 16, 0x28, 0x30, 0x0800 },
    { 0x03, 0x67, { 0x00, 0x03, 0x00, 0x02 }, CRTC_80, TEXT_ATTR, TEXT_GC, DAC_EGA, 80, 25, 16, 0x29, 0x30, 0x1000 },
    { 0x04, 0x63, { 0x09, 0x03, 0x00, 0x02 },
      { 0x2D, 0x27, 0x28, 0x90, 0x2B, 0x80, 0xBF, 0x1F, 0x00, 0xC1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x9C, 0x8E, 0x8F, 0x14, 0x00, 0x96, 0xB9, 0xA2, 0xFF },
      { 0x00, 0x13, 0x15, 0x17, 0x02, 0x04, 0x06, 0x07, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
        0x01, 0x00, 0x03, 0x00, 0x00 },
      { 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x0F, 0x00, 0xFF }, DAC_CGA, 40, 25, 8, 0x2A, 0x30, 0x4000 },
    { 0x06, 0x63, { 0x01, 0x01, 0x00, 0x06 },
      { 0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F, 0x00, 0xC1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x9C, 0x8E, 0x8F, 0x28, 0x00, 0x96, 0xB9, 0xC2, 0xFF },
      { 0x00, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17, 0x17,
        0x01, 0x00, 0x01, 0x00, 0x00 },
      { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0D, 0x00, 0xFF }, DAC_CGA, 80, 25, 8, 0x1E, 0x3F, 0x4000 },
    { 0x0D, 0x63, { 0x09, 0x0F, 0x00, 0x06 },
      { 0x2D, 0x27, 0x28, 0x90, 0x2B, 0x80, 0xBF, 0x1F, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x9C, 0x8E, 0x8F, 0x14, 0x00, 0x96, 0xB9, 0xE3, 0xFF }, LOW_ATTR, PLANAR_GC, DAC_CGA, 40, 25, 8, 0x29, 0x30, 0x2000 },
    { 0x0E, 0x63, { 0x01, 0x0F, 0x00, 0x06 },
      { 0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x9C, 0x8E, 0x8F, 0x28, 0x00, 0x96, 0xB9, 0xE3, 0xFF }, LOW_ATTR, PLANAR_GC, DAC_CGA, 80, 25, 8, 0x29, 0x30, 0x4000 },
    { 0x10, 0xA3, { 0x01, 0x0F, 0x00, 0x06 },
      { 0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x83, 0x85, 0x5D, 0x28, 0x0F, 0x63, 0xBA, 0xE3, 0xFF }, EGA_ATTR, PLANAR_GC, DAC_EGA, 80, 25, 14, 0x29, 0x30, 0x8000 },
    { 0x11, 0xE3, { 0x01, 0x0F, 0x00, 0x06 }, CRTC_480,
      { 0x00, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F, 0x3F,
        0x01, 0x00, 0x01, 0x00, 0x00 }, PLANAR_GC, DAC_EGA, 80, 30, 16, 0x29, 0x30, 0xA000 },
    { 0x12, 0xE3, { 0x01, 0x0F, 0x00, 0x06 }, CRTC_480, EGA_ATTR, PLANAR_GC, DAC_EGA, 80, 30, 16, 0x29, 0x30, 0xA000 },
    { 0x13, 0x63, { 0x01, 0x0F, 0x00, 0x0E },
      { 0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F, 0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x9C, 0x8E, 0x8F, 0x28, 0x40, 0x96, 0xB9, 0xA3, 0xFF },
      { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
        0x41, 0x00, 0x0F, 0x00, 0x00 },
      { 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0F, 0xFF }, DAC_VGA, 40, 25, 8, 0x29, 0x30, 0xFA00 },
    // VESA's 800x600 in 16 colours (102h), the one SVGA mode with a BIOS number of its own: 12h's
    // planes, 100 bytes a line, 60000 a plane.
    { 0x6A, 0xE3, { 0x01, 0x0F, 0x00, 0x06 },
      { 0x7A, 0x63, 0x64, 0x9D, 0x67, 0x92, 0x77, 0xF0, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x5D, 0x8F, 0x57, 0x32, 0x00, 0x5B, 0x75, 0xE3, 0xFF }, EGA_ATTR, PLANAR_GC, DAC_EGA, 100, 37, 16, 0x29, 0x30, 0xEA60 },
};

// Modes 0, 2 and 5 are 1, 3 and 4 with the colour burst off: a VGA shows them in colour all the same.
static const struct vmode *mode_of(uint8_t m) {
    if (m == 0x00 || m == 0x02) m++;
    else if (m == 0x05) m = 0x04;
    for (unsigned i = 0; i < sizeof g_modes / sizeof g_modes[0]; i++)
        if (g_modes[i].mode == m) return &g_modes[i];
    return 0;
}

// The DAC as the BIOS loads it for each kind of mode, 6 bits a component.
static void dac_load(struct vga16 *v, int kind) {
    memset(v->dac, 0, sizeof v->dac);
    if (kind == DAC_VGA) {
        // The VGA's default 256: the 16 EGA colours, 16 greys, then 9 rings of 24 hues -- three
        // intensities, each at three saturations -- and 8 blacks.
        static const uint8_t grey[16] = { 0, 5, 8, 11, 14, 17, 20, 24, 28, 32, 36, 40, 45, 50, 56, 63 };
        static const uint8_t ring[3][4] = { { 63, 0, 31, 45 }, { 28, 0, 14, 20 }, { 16, 0, 8, 11 } };
        for (int i = 0; i < 16; i++) {
            int r = (i & 4 ? 42 : 0) + (i & 8 ? 21 : 0), g = (i & 2 ? 42 : 0) + (i & 8 ? 21 : 0),
                b = (i & 1 ? 42 : 0) + (i & 8 ? 21 : 0);
            if (i == 6) g = 21;                                  // brown, not dark yellow
            v->dac[i][0] = (uint8_t)r; v->dac[i][1] = (uint8_t)g; v->dac[i][2] = (uint8_t)b;
            v->dac[16 + i][0] = v->dac[16 + i][1] = v->dac[16 + i][2] = grey[i];
        }
        int n = 32;
        for (int k = 0; k < 3; k++)
            for (int sat = 1; sat < 4; sat++) {
                int hi = ring[k][0], lo = ring[k][sat], s[5];
                for (int j = 0; j < 5; j++) s[j] = lo + (hi - lo) * j / 4;
                // blue, round through magenta, red, yellow, green and cyan, back to blue
                static const uint8_t hue[24][3] = {
                    { 0, 0, 4 }, { 1, 0, 4 }, { 2, 0, 4 }, { 3, 0, 4 }, { 4, 0, 4 }, { 4, 0, 3 }, { 4, 0, 2 }, { 4, 0, 1 },
                    { 4, 0, 0 }, { 4, 1, 0 }, { 4, 2, 0 }, { 4, 3, 0 }, { 4, 4, 0 }, { 3, 4, 0 }, { 2, 4, 0 }, { 1, 4, 0 },
                    { 0, 4, 0 }, { 0, 4, 1 }, { 0, 4, 2 }, { 0, 4, 3 }, { 0, 4, 4 }, { 0, 3, 4 }, { 0, 2, 4 }, { 0, 1, 4 } };
                for (int h = 0; h < 24; h++, n++)
                    for (int c = 0; c < 3; c++) v->dac[n][c] = (uint8_t)s[hue[h][c]];
            }
        return;
    }
    for (int i = 0; i < 64; i++) {
        int r, g, b;
        if (kind == DAC_EGA) {                                   // rgbRGB: a third and two thirds
            r = (i & 4 ? 42 : 0) + (i & 32 ? 21 : 0);
            g = (i & 2 ? 42 : 0) + (i & 16 ? 21 : 0);
            b = (i & 1 ? 42 : 0) + (i & 8 ? 21 : 0);
        } else {                                                 // the 200-line modes': bit 4 intensity
            int in = i & 16 ? 21 : 0;
            r = (i & 4 ? 42 : 0) + in;
            g = (i & 2 ? 42 : 0) + in;
            b = (i & 1 ? 42 : 0) + in;
            if ((i & 0x17) == 6) g = 21;                         // brown
        }
        v->dac[i][0] = (uint8_t)r; v->dac[i][1] = (uint8_t)g; v->dac[i][2] = (uint8_t)b;
    }
}

// --- the memory ------------------------------------------------------------------

// Planes at A000, sequential: a planar graphics mode, or -- in text mode -- a program reaching plane 2's
// fonts, as it does with the map mask 04h, odd/even off and A000 mapped.
static int is_planar(const struct vga16 *v) {
    return !(v->seq[4] & 0x08) && (v->seq[4] & 0x04) && (v->gc[6] >> 2 & 3) <= 1;
}

// Odd/even's view at A000 (its 64 KiB mapped, chain-4 and the odd/even switch off): the bytes B800 shows,
// where a real VGA reads the same planes 0 and 1. WIN386's VDD saves and restores a DOS window's text
// through it; a standard mode never sets it.
static int is_text_at_a000(const struct vga16 *v) { return !(v->seq[4] & 0x0C) && (v->gc[6] >> 2 & 3) == 1; }

// The mmio window on or off as the registers now say, a graphics mode's picture copied across when it
// changes (13h's chained bytes are mode X's planes; text's font, in plane 2, stays): `planar` 1 a graphics
// mode's window, 2 text mode's reach into plane 2 -- the fonts, which nothing copies -- decided as the
// window opens; 3 the text at A000 (is_text_at_a000()), which copies nothing either.
static void remap(struct dos16 *d) {
    struct vga16 *v = &d->vga;
    if (d->vga_away) return;
    if (et4k16_owns(d)) {                           // the ET4000's 256 colours: its window, over video memory
        v->planar = 0;
        et4k16_window(d);
        return;
    }
    if (v->et.window) {                             // ...no longer: the VGA's own window, decided afresh, bank 0 under it
        v->et.window = 0;
        v->planar = 0;
        cpu16_set_mmio(&d->cpu, CPU16_MMIO_VGA, WIN, 0);
        vbe16_bank(d, 0);
    }
    int was = v->chained;
    if (v->seq[4] & 0x08) v->chained = 1;
    else if (!(v->gc[6] & 1)) v->chained = 0;
    int p = is_planar(v) ? (v->gc[6] & 1 ? 1 : 2) : is_text_at_a000(v) ? 3 : 0;
    int planes = p == 1 || p == 2, had = v->planar == 1 || v->planar == 2;
    if (p == v->planar || (planes && had)) return;   // 1 and 2 are one window over the planes
    uint8_t *w = d->mem + WIN;
    if (p == 1 && !had && was) for (uint32_t a = 0; a < 0x10000; a++) v->planes[a & 3][a >> 2] = w[a];
    else if (!planes && v->planar == 1) for (uint32_t a = 0; a < 0x10000; a++) w[a] = v->planes[a & 3][a >> 2];
    v->planar = (uint8_t)p;
    cpu16_set_mmio(&d->cpu, CPU16_MMIO_VGA, WIN, p ? 0x10000u : 0);
}

static uint8_t ror8(uint8_t v, unsigned n) { return (uint8_t)(n ? (v >> n | v << (8 - n)) : v); }

// A byte through the latches: plane p's byte at cell[p * stride] -- the VGA's planes 64 KiB apart, the
// ET4000's video memory with the four interleaved (et4k16.c).
static inline uint8_t cell_read(struct vga16 *v, const uint8_t *cell, size_t stride) {
    for (int p = 0; p < 4; p++) v->latch[p] = cell[p * stride];
    if (!(v->gc[5] & 0x08)) return v->latch[v->gc[4] & 3];      // read mode 0: one plane
    uint8_t r = 0xFF;                                            // read mode 1: the colour compare
    for (int p = 0; p < 4; p++)
        if (v->gc[7] >> p & 1) r &= (uint8_t)~(v->latch[p] ^ (v->gc[2] >> p & 1 ? 0xFF : 0x00));
    return r;
}

static inline void cell_write(struct vga16 *v, uint8_t *cell, size_t stride, uint8_t val) {
    uint8_t out[4], mask = v->gc[8];
    unsigned mode = v->gc[5] & 3, fn = v->gc[3] >> 3 & 3;
    switch (mode) {
    case 1:                                                      // the latches, as they are
        for (int p = 0; p < 4; p++)
            if (v->seq[2] >> p & 1) cell[p * stride] = v->latch[p];
        return;
    case 2:                                                      // the byte's low 4 bits, a colour
        for (int p = 0; p < 4; p++) out[p] = val >> p & 1 ? 0xFF : 0x00;
        break;
    case 3:                                                      // set/reset's colour, the byte a mask
        mask &= ror8(val, v->gc[3] & 7);
        for (int p = 0; p < 4; p++) out[p] = v->gc[0] >> p & 1 ? 0xFF : 0x00;
        break;
    default:
        val = ror8(val, v->gc[3] & 7);
        for (int p = 0; p < 4; p++) out[p] = v->gc[1] >> p & 1 ? (v->gc[0] >> p & 1 ? 0xFF : 0x00) : val;
        break;
    }
    for (int p = 0; p < 4; p++) {
        if (!(v->seq[2] >> p & 1)) continue;
        uint8_t x = out[p], l = v->latch[p];
        if (fn == 1) x &= l;
        else if (fn == 2) x |= l;
        else if (fn == 3) x ^= l;
        cell[p * stride] = (uint8_t)((x & mask) | (l & ~mask));
    }
}

// `planes` are the card's first bank; the ET4000's others (3CDh, 0 on a VGA) are et4k16.c's video memory.
static uint8_t plane_read(struct dos16 *d, uint32_t off) {
    struct vga16 *v = &d->vga;
    uint8_t *far = v->et.bank ? et4k16_plane_cell(d, v->et.bank >> 4, off) : 0;
    return far ? cell_read(v, far, 1) : cell_read(v, &v->planes[0][off], sizeof v->planes[0]);
}
static void plane_write(struct dos16 *d, uint32_t off, uint8_t val) {
    struct vga16 *v = &d->vga;
    uint8_t *far = v->et.bank ? et4k16_plane_cell(d, v->et.bank & 15, off) : 0;
    if (far) cell_write(v, far, 1, val);
    else cell_write(v, &v->planes[0][off], sizeof v->planes[0], val);
}
uint8_t vga16_cell_read(struct vga16 *v, const uint8_t *cell, size_t stride) { return cell_read(v, cell, stride); }
void vga16_cell_write(struct vga16 *v, uint8_t *cell, size_t stride, uint8_t val) { cell_write(v, cell, stride, val); }

// The window's bytes, each through the latches in turn (a word's low byte first, as the bus splits it).
static uint32_t mmio_rd(struct cpu16 *c, uint32_t at, unsigned size) {
    struct dos16 *d = c->user;
    if (d->vga.et.window > 1) return et4k16_mmio_rd(d, at - WIN, size);   // the ET4000's split or unchained window
    uint32_t v = 0;
    if (d->vga.planar == 3) {                       // odd/even's bytes: the text's first 32 KiB, an open bus past them
        for (unsigned i = 0; i < size; i++) {
            uint32_t o = at + i - WIN;
            v |= (uint32_t)(o < 0x8000 ? d->mem[TEXT + o] : 0xFF) << 8 * i;
        }
        return v;
    }
    for (unsigned i = 0; i < size; i++) v |= (uint32_t)plane_read(d, at + i - WIN) << 8 * i;
    return v;
}

static void mmio_wr(struct cpu16 *c, uint32_t at, uint32_t v, unsigned size) {
    struct dos16 *d = c->user;
    if (d->vga.et.window > 1) {
        et4k16_mmio_wr(d, at - WIN, v, size);
        return;
    }
    if (d->vga.planar == 3) {
        for (unsigned i = 0; i < size; i++)
            if (at + i - WIN < 0x8000) d->mem[TEXT + at + i - WIN] = (uint8_t)(v >> 8 * i);
        return;
    }
    for (unsigned i = 0; i < size; i++) plane_write(d, at + i - WIN, (uint8_t)(v >> 8 * i));
}

// --- the ports -------------------------------------------------------------------

static const uint8_t g_seq_n = 5, g_gc_n = 9, g_crtc_n = 0x19;

int vga16_port_in(struct dos16 *d, uint16_t port, uint8_t *out) {
    struct vga16 *v = &d->vga;
    if (d->video == DOS16_VIDEO_ET4000 && et4k16_port_in(d, port, out)) return 1;
    switch (port) {
    case 0x3C0: *out = (uint8_t)(v->attr_i); return 1;
    case 0x3C1: *out = v->attr_i % 32 < 0x15 ? v->attr[v->attr_i % 32] : 0; return 1;
    case 0x3C2: *out = 0x10; return 1;                           // input status 0: the switch sense
    case 0x3C4: *out = v->seq_i; return 1;
    case 0x3C5: *out = v->seq_i < g_seq_n ? v->seq[v->seq_i] : 0; return 1;
    case 0x3C6: *out = v->pel_mask; return 1;
    case 0x3C7: *out = v->dac_reading ? 0x03 : 0x00; return 1;
    case 0x3C8: *out = v->dac_w; return 1;
    case 0x3C9:
        *out = v->dac[v->dac_r][v->dac_c];
        if (++v->dac_c == 3) { v->dac_c = 0; v->dac_r++; }
        return 1;
    case 0x3CA: *out = 0; return 1;                              // the feature control
    case 0x3CC: *out = v->misc; return 1;
    case 0x3CE: *out = v->gc_i; return 1;
    case 0x3CF: *out = v->gc_i < g_gc_n ? v->gc[v->gc_i] : 0; return 1;
    case 0x3B4: case 0x3D4: *out = v->crtc_i; return 1;
    case 0x3B5: case 0x3D5:
        *out = v->crtc_i < g_crtc_n ? v->crtc[v->crtc_i] : v->crtc_i == 0x69 ? d->vbe.start_hi
             : v->crtc_i == 0x6A ? d->vbe.bank : 0;
        return 1;
    case 0x3BA: case 0x3DA: v->attr_data = 0; return 0;          // the flip-flop to its index; pc16.c the bits
    default: return 0;
    }
}

// THE DISPLAY START AND THE PANNING ARE TAKEN ONCE A FRAME, as a VGA's CRTC takes them (and DOSBox):
// the start as the vertical retrace begins, the panning as it ends -- a program scrolling smoothly writes
// the start in the picture and the panning in the retrace, and a frame drawn from the registers between
// the two (Jazz Jackrabbit's) is off by up to 3 pixels. Each boundary's count from emulated time:
static uint64_t start_epoch(uint64_t ns) { return (ns + DOS16_VRETRACE_NS) / DOS16_FRAME_NS; }
static uint64_t pan_epoch(uint64_t ns) { return ns / DOS16_FRAME_NS; }
// When the picture is taken: inside the vertical retrace -- where a VGA shows nothing, and the new start
// already holds with the old panning -- the instant before it began, the frame a monitor showed last.
static uint64_t shown_ns(const struct dos16 *d) {
    uint64_t t = pc16_now_ns(d), phase = t % DOS16_FRAME_NS;
    return phase >= DOS16_FRAME_NS - DOS16_VRETRACE_NS ? t - (phase - (DOS16_FRAME_NS - DOS16_VRETRACE_NS)) - 1 : t;
}

// Before a write: the value the boundary `e` found, kept the first time a write follows that boundary
// (and the one before it, for a picture taken in the retrace).
static void latch_write(struct vga16_latch *l, uint64_t e, uint32_t now) {
    if (l->epoch != e) {
        l->prev_epoch = l->epoch;
        l->prev = l->before;
        l->epoch = e;
        l->before = now;
    }
}
// The value shown from boundary `e` on: what that boundary found if anything was written since -- or,
// asked one back, what it found then, or (nothing written in between) what the next boundary found.
// Asked for a boundary with nothing written after it, the register.
static uint32_t latched(const struct vga16_latch *l, uint64_t e, uint32_t now) {
    if (l->epoch == UINT64_MAX || l->epoch < e) return now;
    if (l->epoch == e) return l->before;
    return l->prev_epoch == e ? l->prev : l->before;
}

// The display start: 0Ch and 0Dh, and the ET4000's 33h bits 16-17 (0 on the VGA).
static uint32_t start_reg(const struct vga16 *v) { return (uint32_t)(v->et.crtc[3] & 3) << 16 | v->crtc[0x0C] << 8 | v->crtc[0x0D]; }

void vga16_shown(const struct dos16 *d, unsigned *start, unsigned *pan) {
    const struct vga16 *v = &d->vga;
    uint64_t now = shown_ns(d);
    *start = latched(&v->start_l, start_epoch(now), start_reg(v));
    *pan = latched(&v->pan_l, pan_epoch(now), v->attr[0x13]);
}

void vga16_settle(struct dos16 *d) {
    d->vga.start_l.epoch = d->vga.pan_l.epoch = d->vga.start_l.prev_epoch = d->vga.pan_l.prev_epoch = UINT64_MAX;
}

void vga16_start_hi(struct dos16 *d, uint8_t hi) {
    struct vga16 *v = &d->vga;
    latch_write(&v->start_l, start_epoch(pc16_now_ns(d)), start_reg(v));
    v->et.crtc[3] = (uint8_t)((v->et.crtc[3] & ~3) | (hi & 3));
}

void vga16_set_start(struct dos16 *d, uint16_t start) {
    struct vga16 *v = &d->vga;
    latch_write(&v->start_l, start_epoch(pc16_now_ns(d)), start_reg(v));
    v->crtc[0x0C] = (uint8_t)(start >> 8);
    v->crtc[0x0D] = (uint8_t)start;
}

int vga16_port_out(struct dos16 *d, uint16_t port, uint8_t val) {
    struct vga16 *v = &d->vga;
    if (d->video == DOS16_VIDEO_ET4000 && et4k16_port_out(d, port, val)) return 1;
    switch (port) {
    case 0x3C0:
        if (!v->attr_data) v->attr_i = val & 0x3F;
        else if ((v->attr_i & 0x1F) < 0x15) {
            if ((v->attr_i & 0x1F) == 0x13) latch_write(&v->pan_l, pan_epoch(pc16_now_ns(d)), v->attr[0x13]);
            v->attr[v->attr_i & 0x1F] = val;
            if ((v->attr_i & 0x1F) == 0x10 && d->video == DOS16_VIDEO_ET4000) remap(d);   // 256 colours on or off
        }
        v->attr_data ^= 1;
        return 1;
    case 0x3C2: v->misc = val; return 1;
    case 0x3C4: v->seq_i = val & 7; return 1;
    case 0x3C5:
        if (v->seq_i < g_seq_n) v->seq[v->seq_i] = val;
        if (v->seq_i == 4) remap(d);
        return 1;
    case 0x3C6: v->pel_mask = val; return 1;
    case 0x3C7: v->dac_r = val; v->dac_c = 0; v->dac_reading = 1; return 1;
    case 0x3C8: v->dac_w = val; v->dac_c = 0; v->dac_reading = 0; return 1;
    case 0x3C9:
        v->dac_part[v->dac_c] = d->vbe.dac8 ? val : val & 0x3F;
        if (++v->dac_c == 3) {
            memcpy(v->dac[v->dac_w], v->dac_part, 3);
            v->dac_c = 0;
            v->dac_w++;
        }
        return 1;
    case 0x3CE: v->gc_i = val & 0x0F; return 1;
    case 0x3CF:
        if (v->gc_i < g_gc_n) v->gc[v->gc_i] = val;
        if (v->gc_i == 6) remap(d);
        return 1;
    case 0x3B4: case 0x3D4: v->crtc_i = val; return 1;
    case 0x3B5: case 0x3D5:
        // The S3's CR69h and CR6Ah, which VESA's protected-mode interface writes (vbe16.c).
        if (v->crtc_i == 0x69) d->vbe.start_hi = val & 0x1F;
        else if (v->crtc_i == 0x6A) vbe16_bank(d, val);
        if (v->crtc_i >= g_crtc_n) return 1;
        if ((v->crtc[0x11] & 0x80) && v->crtc_i <= 7) {          // registers 0-7 locked, but for line compare's bit
            if (v->crtc_i == 7) v->crtc[7] = (uint8_t)((v->crtc[7] & ~0x10) | (val & 0x10));
            return 1;
        }
        if (v->crtc_i == 0x0C || v->crtc_i == 0x0D) latch_write(&v->start_l, start_epoch(pc16_now_ns(d)), start_reg(v));
        v->crtc[v->crtc_i] = val;
        return 1;
    default: return 0;
    }
}

// --- the BIOS's modes and drawing ------------------------------------------------

static void wr16(struct dos16 *d, uint32_t a, uint16_t v) { dos16_wr16(d, a, v); }   // the BIOS's: through the page tables

// Character map m's place in plane 2: maps 0-3 at 16 KiB steps, 4-7 8 KiB above them.
static uint32_t map_off(unsigned m) { return (m & 3) * 0x4000u + (m >> 2 & 1) * 0x2000u; }

void vga16_font_load(struct dos16 *d, unsigned map, const uint8_t *src, unsigned h, unsigned first, unsigned n) {
    if (d->vga_away) return;
    uint8_t *f = d->vga.planes[2] + map_off(map & 7);
    for (unsigned i = 0; i < n && first + i < 256; i++) {
        memcpy(f + (first + i) * 32u, src + i * h, h < 32 ? h : 32);
        if (h < 32) memset(f + (first + i) * 32u + h, 0, 32 - h);
    }
}

void vga16_font_fill(struct dos16 *d) {
    if (vga16_graphics(d)) return;
    const uint8_t *f = d->vga.planes[2];
    for (unsigned i = 0; i < 256 * 32; i++) if (f[i]) return;
    unsigned h = vga16_char_h(d);
    vga16_font_load(d, 0, h == 8 ? vga16_font8 : h == 14 ? vga16_font14 : vga16_font, h, 0, 256);
}

void vga16_text_cell_h(struct dos16 *d, unsigned h) {
    struct vga16 *v = &d->vga;
    if (h < 1 || h > 32 || vga16_graphics(d)) return;
    unsigned lines = (v->crtc[0x12] | (v->crtc[7] & 0x02) << 7 | (v->crtc[7] & 0x40) << 3) + 1u;
    unsigned rows = lines / h, cols = d->mem[BDA(0x4A)] == 40 ? 40u : DOS16_COLS;
    if (rows > DOS16_ROWS_MAX) rows = DOS16_ROWS_MAX;
    unsigned end = h > 8 ? h - 2 : h - 1, start = end ? end - 1 : 0;   // the cursor's lines, as IBM's BIOS puts them
    v->crtc[9] = (uint8_t)((v->crtc[9] & 0xE0) | (h - 1));
    v->crtc[0x0A] = (uint8_t)start;
    v->crtc[0x0B] = (uint8_t)end;
    v->crtc[0x14] = (uint8_t)(h - 1);                          // the underline
    d->mem[BDA(0x84)] = (uint8_t)(rows - 1);
    wr16(d, BDA(0x85), (uint16_t)h);
    wr16(d, BDA(0x4C), (uint16_t)(rows * cols * 2));
    wr16(d, BDA(0x60), (uint16_t)(start << 8 | end));
}

void vga16_init(struct dos16 *d) {
    struct cpu16_mmio *m = &d->cpu.mmio[CPU16_MMIO_VGA];
    m->rd = mmio_rd;
    m->wr = mmio_wr;
    cpu16_set_mmio(&d->cpu, CPU16_MMIO_VGA, WIN, 0);
    vga16_set_mode(d, 3, 1);
}

// What a mode set leaves in the registers a program can write: the mode's own table alone, whatever was there.
static void mode_regs(struct vga16 *v, const struct vmode *m) {
    v->et.bank = 0;                                              // the ET4000's banks, its start and overflow bits
    v->et.crtc[0x03] = v->et.crtc[0x04] = v->et.crtc[0x05] = v->et.crtc[0x0F] = 0;
    v->et.attr16 = 0;
    v->misc = m->misc;
    v->seq[0] = 0x03;
    memcpy(v->seq + 1, m->seq, 4);
    memcpy(v->crtc, m->crtc, sizeof v->crtc);
    if (!(m->gc[6] & 1)) { v->crtc[0x0A] = 0x0D; v->crtc[0x0B] = 0x0E; }
    else v->crtc[0x0A] = 0x20;
    memcpy(v->attr, m->attr, sizeof v->attr);
    memcpy(v->gc, m->gc, sizeof v->gc);
    v->pel_mask = 0xFF;
    dac_load(v, m->dac);
}

int vga16_set_mode(struct dos16 *d, uint8_t mode, int clear) {
    const struct vmode *m = mode_of(mode);
    if (!m) return d->video == DOS16_VIDEO_ET4000 ? et4k16_set_mode(d, mode, clear) : -1;
    struct vga16 *v = &d->vga;
    vbe16_reset(d);                                              // bank 0 at A000, the DAC's 6 bits, no VESA mode
    mode_regs(v, m);
    vga16_settle(d);                                             // a mode set is seen at once
    v->attr_i = 0x20;                                            // the palette loaded: the screen shown
    v->attr_data = 0;
    v->dac_w = v->dac_r = v->dac_c = v->dac_reading = 0;
    remap(d);
    if (clear) {                                                 // through the page tables: a DOS window's
        uint8_t *w = dos16_lin(d, WIN, 0x10000), *t = dos16_lin(d, TEXT, 0x8000);   // memory is its VM's, not the card's
        if (w) memset(w, 0, 0x10000);
        memset(v->planes, 0, sizeof v->planes);
        if (t && !(m->gc[6] & 1))
            for (uint32_t i = 0; i < 0x8000; i += 2) { t[i] = ' '; t[i + 1] = 0x07; }
        else if (t) memset(t, 0, 0x8000);
    }
    if (!(m->gc[6] & 1))                                         // text: the ROM's font into map 0, as the BIOS loads it
        vga16_font_load(d, 0, m->char_h == 8 ? vga16_font8 : m->char_h == 14 ? vga16_font14 : vga16_font, m->char_h,
                        0, 256);
    dos16_wr8(d, BDA(0x49), mode & 0x7F);
    wr16(d, BDA(0x4A), m->cols);
    wr16(d, BDA(0x4C), m->page);
    wr16(d, BDA(0x4E), 0);
    for (unsigned i = 0; i < 16; i++) dos16_wr8(d, BDA(0x50 + i), 0);   // every page's cursor home
    dos16_wr8(d, BDA(0x62), 0);
    wr16(d, BDA(0x60), m->gc[6] & 1 ? 0x0000 : 0x0D0E);
    dos16_wr8(d, BDA(0x65), m->cga_mode);
    dos16_wr8(d, BDA(0x66), m->cga_pal);
    dos16_wr8(d, BDA(0x84), (uint8_t)(m->rows - 1));
    wr16(d, BDA(0x85), m->char_h);
    dos16_wr8(d, BDA(0x87), (uint8_t)(0x60 | (clear ? 0 : 0x80)));
    // INT 43h: the font for this many lines; INT 1Fh: the 8x8 font's upper half, as the CGA modes draw it.
    uint16_t font = m->char_h == 8 ? FONT8_OFF : m->char_h == 14 ? FONT14_OFF : FONT16_OFF;
    wr16(d, 0x43 * 4, font);
    wr16(d, 0x43 * 4 + 2, DOS16_BIOS_SEG);
    wr16(d, 0x1F * 4, FONT8_OFF + 128 * 8);
    wr16(d, 0x1F * 4 + 2, DOS16_BIOS_SEG);
    mouse16_mode(d);                                             // MOUSE.COM hooks INT 10h for this
    return 0;
}

unsigned vga16_mode_clears(uint8_t mode, uint16_t *seg, uint16_t *fill) {
    const struct vmode *m = mode_of(mode);
    if (!m) return 0;
    unsigned map = m->gc[6] >> 2 & 3;                            // the graphics controller's: A000, or 32 KiB at B000 or B800
    *seg = map == 2 ? 0xB000 : map == 3 ? 0xB800 : 0xA000;
    *fill = m->gc[6] & 1 ? 0x0000 : 0x0720;
    return map >= 2 ? 0x4000 : 0x8000;
}

// A mode set's register writes in the order a VGA BIOS makes them: the sequencer held in reset around
// the clock, the misc output, the CRTC unlocked then written whole, 3DAh read for the attribute
// controller's flip-flop, its 15h registers, the graphics controller, the whole DAC, the screen shown.
// (port, value) triples into `out`, a port with bit 15 set a read: what INT 10h's guest half replays
// after the host set the mode (bios16.c), so a V86 monitor that traps the ports -- WIN386's display
// driver keeps its copy of every register by trapping them -- sees the mode it asked for. Of the mode and the
// card alone, never the registers as they are: another virtual machine may have set its own mode since.
static unsigned mode_writes(const struct dos16 *d, uint8_t mode, uint8_t *out, unsigned cap) {
    static struct vga16 regs;                                    // its registers alone are touched, not its planes
    struct vga16 *v = &regs;
    const struct vmode *m = mode_of(mode);
    int et = !m && d->video == DOS16_VIDEO_ET4000 && et4k16_mode_size(mode, &(unsigned){ 0 }, &(unsigned){ 0 });
    if (et) m = mode_of(0x13);
    if (!m) return 0;
    mode_regs(v, m);
    if (et) et4k16_mode_regs(v, mode);
    unsigned n = 0;
#define PUT(port, val) do { if (n < cap) { out[n * 3] = (uint8_t)(port); out[n * 3 + 1] = (uint8_t)((port) >> 8); \
                                           out[n * 3 + 2] = (uint8_t)(val); n++; } } while (0)
    uint16_t crtc = v->misc & 1 ? 0x3D4 : 0x3B4;
    if (d->video == DOS16_VIDEO_ET4000) n = et4k16_mode_writes(v, out, cap);   // the key, its registers, the banks
    PUT(0x3C4, 0x00); PUT(0x3C5, 0x01);                          // synchronous reset
    for (int i = 1; i < 5; i++) { PUT(0x3C4, i); PUT(0x3C5, v->seq[i]); }
    PUT(0x3C2, v->misc);
    PUT(0x3C4, 0x00); PUT(0x3C5, 0x03);
    PUT(crtc, 0x11); PUT(crtc + 1, v->crtc[0x11] & 0x7F);        // 0-7 writable
    for (int i = 0; i < 0x19; i++) { PUT(crtc, i); PUT(crtc + 1, v->crtc[i]); }
    PUT(0x8000 | (crtc + 6), 0);                                 // the flip-flop to the index
    for (int i = 0; i < 0x15; i++) { PUT(0x3C0, i); PUT(0x3C0, v->attr[i]); }
    for (int i = 0; i < 9; i++) { PUT(0x3CE, i); PUT(0x3CF, v->gc[i]); }
    PUT(0x3C6, v->pel_mask);
    PUT(0x3C8, 0x00);
    for (int i = 0; i < 256; i++) for (int k = 0; k < 3; k++) PUT(0x3C9, v->dac[i][k]);
    PUT(0x3C0, 0x20);                                            // the palette loaded: the screen shown
#undef PUT
    return n;
}

int vga16_mode_write(const struct dos16 *d, uint8_t mode, unsigned i, uint16_t *port, uint8_t *val) {
    static uint8_t list[1024 * 3];                               // the last mode asked about: one at a time asks for each
    static unsigned n;
    static int of = -1;
    int key = d->video << 8 | mode;
    if (key != of) {
        n = mode_writes(d, mode, list, sizeof list / 3);
        of = key;
    }
    if (i >= n) return 0;
    *port = (uint16_t)(list[i * 3] | list[i * 3 + 1] << 8);
    *val = list[i * 3 + 2];
    return 1;
}

// What kind of picture the registers make.
enum { K_TEXT, K_CGA2, K_CGA1, K_PLANAR, K_256, K_MODEX };

static int kind_of(const struct vga16 *v) {
    if (!(v->gc[6] & 1)) return K_TEXT;
    if (!(v->crtc[0x17] & 1)) return v->gc[5] & 0x20 ? K_CGA2 : K_CGA1;   // CGA's interleaved lines
    if (v->attr[0x10] & 0x40) return v->seq[4] & 0x08 ? K_256 : K_MODEX;
    return K_PLANAR;
}

int vga16_graphics(const struct dos16 *d) { return kind_of(&d->vga) != K_TEXT; }

unsigned vga16_char_h(const struct dos16 *d) {
    unsigned h = (unsigned)(d->mem[BDA(0x85)] | d->mem[BDA(0x86)] << 8);
    return h == 8 || h == 14 || h == 16 ? h : 16;
}

static unsigned line_bytes(const struct vga16 *v) { return v->crtc[0x13] * 2u; }

static uint32_t cga_at(unsigned x_byte, unsigned y) { return TEXT + (y & 1) * 0x2000u + (y >> 1) * 80u + x_byte; }

// Bit 7 of `colour` XORs, as the BIOS has it -- but not in the 256-colour modes, whose colours use
// all eight bits.
void vga16_pixel_put(struct dos16 *d, unsigned page, unsigned x, unsigned y, uint8_t colour) {
    struct vga16 *v = &d->vga;
    if (vbe16_packed(d)) {
        vbe16_pixel_put(d, x, y, colour);              // 256 colours: bit 7 is a colour, as in 13h
        return;
    }
    if (et4k16_owns(d)) {
        et4k16_pixel_put(d, x, y, colour);
        return;
    }
    int k = kind_of(v), xor = (colour & 0x80) && k != K_256 && k != K_MODEX;
    switch (k) {
    case K_CGA2: {
        if (x >= 320 || y >= 200) return;
        uint8_t *b = d->mem + cga_at(x / 4, y);
        unsigned sh = 6 - 2 * (x & 3);
        uint8_t bits = (uint8_t)((colour & 3) << sh);
        *b = xor ? (uint8_t)(*b ^ bits) : (uint8_t)((*b & ~(3u << sh)) | bits);
        return;
    }
    case K_CGA1: {
        if (x >= 640 || y >= 200) return;
        uint8_t *b = d->mem + cga_at(x / 8, y), bit = (uint8_t)(0x80 >> (x & 7));
        if (xor) { if (colour & 1) *b ^= bit; }
        else *b = colour & 1 ? (uint8_t)(*b | bit) : (uint8_t)(*b & ~bit);
        return;
    }
    case K_PLANAR: {
        uint32_t off = page * (uint32_t)(d->mem[BDA(0x4C)] | d->mem[BDA(0x4D)] << 8) + y * line_bytes(v) + x / 8;
        if (off >= 0x10000) return;
        uint8_t bit = (uint8_t)(0x80 >> (x & 7));
        for (int p = 0; p < 4; p++) {
            uint8_t *b = &v->planes[p][off];
            int on = colour >> p & 1;
            if (xor) { if (on) *b ^= bit; }
            else *b = on ? (uint8_t)(*b | bit) : (uint8_t)(*b & ~bit);
        }
        return;
    }
    case K_256: {
        if (x >= 320 || y >= 200) return;
        uint8_t *b = d->mem + WIN + y * 320u + x;
        *b = xor ? (uint8_t)(*b ^ colour) : colour;
        return;
    }
    case K_MODEX: {
        uint32_t off = y * line_bytes(v) + x / 4;
        if (off >= 0x10000) return;
        uint8_t *b = &v->planes[x & 3][off];
        *b = xor ? (uint8_t)(*b ^ colour) : colour;
        return;
    }
    default: return;
    }
}

uint8_t vga16_pixel_get(struct dos16 *d, unsigned page, unsigned x, unsigned y) {
    struct vga16 *v = &d->vga;
    if (vbe16_packed(d)) return vbe16_pixel_get(d, x, y);
    if (et4k16_owns(d)) return et4k16_pixel_get(d, x, y);
    switch (kind_of(v)) {
    case K_CGA2: return x < 320 && y < 200 ? (uint8_t)(d->mem[cga_at(x / 4, y)] >> (6 - 2 * (x & 3)) & 3) : 0;
    case K_CGA1: return x < 640 && y < 200 ? (uint8_t)(d->mem[cga_at(x / 8, y)] >> (7 - (x & 7)) & 1) : 0;
    case K_PLANAR: {
        uint32_t off = page * (uint32_t)(d->mem[BDA(0x4C)] | d->mem[BDA(0x4D)] << 8) + y * line_bytes(v) + x / 8;
        if (off >= 0x10000) return 0;
        uint8_t c = 0;
        for (int p = 0; p < 4; p++) c |= (uint8_t)((v->planes[p][off] >> (7 - (x & 7)) & 1) << p);
        return c;
    }
    case K_256: return x < 320 && y < 200 ? d->mem[WIN + y * 320u + x] : 0;
    case K_MODEX: {
        uint32_t off = y * line_bytes(v) + x / 4;
        return off < 0x10000 ? v->planes[x & 3][off] : 0;
    }
    default: return 0;
    }
}

// A glyph's rows from the font INT 43h points at (a program may point it at its own); the CGA
// modes' upper 128 characters from INT 1Fh's, as their BIOS drew them.
static const uint8_t *glyph_of(struct dos16 *d, uint8_t ch, unsigned h) {
    int cga = kind_of(&d->vga) == K_CGA1 || kind_of(&d->vga) == K_CGA2;
    unsigned vec = cga && ch >= 0x80 ? 0x1F : 0x43;
    uint16_t off = (uint16_t)(d->mem[vec * 4] | d->mem[vec * 4 + 1] << 8);
    uint16_t seg = (uint16_t)(d->mem[vec * 4 + 2] | d->mem[vec * 4 + 3] << 8);
    unsigned idx = vec == 0x1F ? ch - 0x80u : ch;
    uint32_t a = (uint32_t)seg * 16u + off + idx * h;
    static const uint8_t blank[16];
    return a + h <= DOS16_MEM_SIZE ? d->mem + a : blank;
}

void vga16_glyph(struct dos16 *d, unsigned page, unsigned row, unsigned col, uint8_t ch, uint8_t fg, uint8_t bg) {
    unsigned h = vga16_char_h(d);
    const uint8_t *g = glyph_of(d, ch, h);
    int k = kind_of(&d->vga), xor = (fg & 0x80) && k != K_256 && k != K_MODEX;
    for (unsigned y = 0; y < h; y++)
        for (unsigned x = 0; x < 8; x++) {
            int on = g[y] >> (7 - x) & 1;
            if (xor) { if (on) vga16_pixel_put(d, page, col * 8 + x, row * h + y, fg); }
            else vga16_pixel_put(d, page, col * 8 + x, row * h + y, on ? fg : bg);
        }
}

void vga16_scroll(struct dos16 *d, unsigned page, unsigned top, unsigned left, unsigned bottom, unsigned right,
                  unsigned n, int dir, uint8_t colour) {
    unsigned h = vga16_char_h(d), cols = d->mem[BDA(0x4A)], rows = d->mem[BDA(0x84)] + 1u;
    int k = kind_of(&d->vga);
    uint8_t keep = k == K_256 || k == K_MODEX ? 0xFF : 0x7F;   // never the XOR bit, in the modes that have one
    if (right >= cols) right = cols - 1;
    if (bottom >= rows) bottom = rows - 1;
    if (top > bottom || left > right) return;
    unsigned lines = (bottom - top + 1) * h, x0 = left * 8, x1 = (right + 1) * 8, shift = n * h;
    if (!n || n > bottom - top) shift = lines;
    for (unsigned i = 0; i < lines; i++) {
        unsigned y = dir > 0 ? top * h + i : (bottom + 1) * h - 1 - i;
        if (i + shift < lines) {
            unsigned from = dir > 0 ? y + shift : y - shift;
            for (unsigned x = x0; x < x1; x++) vga16_pixel_put(d, page, x, y, vga16_pixel_get(d, page, x, from) & keep);
        } else {
            for (unsigned x = x0; x < x1; x++) vga16_pixel_put(d, page, x, y, colour & keep);
        }
    }
}

// --- the picture -----------------------------------------------------------------

// A 4-bit (or 2-, 1-bit) pixel through the attribute controller: its DAC index.
static uint8_t attr_dac(const struct vga16 *v, unsigned c) {
    uint8_t a = v->attr[c & 15], hi = (uint8_t)((v->attr[0x14] & 0x0C) << 4);
    if (v->attr[0x10] & 0x80) return (uint8_t)(hi | (v->attr[0x14] & 3) << 4 | (a & 0x0F));
    return (uint8_t)(hi | (a & 0x3F));
}

static uint32_t dac_rgb(const struct dos16 *d, uint8_t i) {
    const uint8_t *c = d->vga.dac[i & d->vga.pel_mask];
    if (d->vbe.dac8) return (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];   // 4F08h's 8 bits a component
    uint32_t r = (uint32_t)(c[0] << 2 | c[0] >> 4), g = (uint32_t)(c[1] << 2 | c[1] >> 4), b = (uint32_t)(c[2] << 2 | c[2] >> 4);
    return r << 16 | g << 8 | b;
}

// How the CRTC scans a graphics mode out: what vga16_snapshot() and the mouse's cursor read pixels by.
struct scan {
    int k;
    unsigned w, h, start, lc_row, off, pan;
};

static void scan_of(const struct dos16 *d, struct scan *sc) {
    const struct vga16 *v = &d->vga;
    uint64_t now = shown_ns(d);
    sc->k = kind_of(v);
    sc->start = latched(&v->start_l, start_epoch(now), start_reg(v));
    if (sc->k == K_CGA2 || sc->k == K_CGA1) {
        sc->w = sc->k == K_CGA2 ? 320 : 640;
        sc->h = 200;
        return;
    }
    // The size from the CRTC: display end in lines, each row repeated by the maximum scan line and
    // the double scan; 8 dots a character clock, two a pixel in the 256-colour modes.
    unsigned vde = v->crtc[0x12] | (v->crtc[7] & 0x02) << 7 | (v->crtc[7] & 0x40) << 3;
    unsigned rep = ((v->crtc[9] & 0x1F) + 1u) * (v->crtc[9] & 0x80 ? 2u : 1u);
    unsigned lc = v->crtc[0x18] | (v->crtc[7] & 0x10) << 4 | (v->crtc[9] & 0x40) << 3;
    sc->w = (v->crtc[1] + 1u) * (sc->k == K_PLANAR ? 8u : 4u);
    sc->h = (vde + 1u) / rep;
    if (sc->w > 1280) sc->w = 1280;
    if (!sc->h) sc->h = 1;
    if (sc->w * sc->h > DOS16_GFX_MAX) sc->h = DOS16_GFX_MAX / sc->w;
    sc->lc_row = (lc + rep) / rep;
    sc->off = sc->k == K_256 ? v->crtc[0x13] * 8u : line_bytes(v);   // 256 colours: the chained byte address
    unsigned pan = latched(&v->pan_l, pan_epoch(now), v->attr[0x13]);
    sc->pan = sc->k == K_PLANAR ? pan & 7 : (pan >> 1) & 3;
}

// Pixel (x, y)'s colour as memory holds it: a CGA mode's 2 or 1 bits, the planes' 4, or a byte.
static inline unsigned raw_at(const struct dos16 *d, const struct scan *sc, unsigned x, unsigned y) {
    const struct vga16 *v = &d->vga;
    if (sc->k == K_CGA2) return (unsigned)(d->mem[cga_at(x / 4, y)] >> (6 - 2 * (x & 3)) & 3);
    if (sc->k == K_CGA1) return (unsigned)(d->mem[cga_at(x / 8, y)] >> (7 - (x & 7)) & 1);
    unsigned line = y >= sc->lc_row ? (y - sc->lc_row) * sc->off : (sc->k == K_256 ? sc->start * 4 : sc->start) + y * sc->off;
    unsigned px = x + (y >= sc->lc_row ? 0 : sc->pan);
    if (sc->k == K_256) return d->mem[WIN + ((line + px) & 0xFFFF)];
    if (sc->k == K_MODEX) return v->planes[px & 3][(line + px / 4) & 0xFFFF];
    unsigned a = (line + px / 8) & 0xFFFF, b = 7 - (px & 7), c = 0;
    const uint8_t *far = y < sc->lc_row && sc->start >> 16 ? et4k16_plane_cell(d, sc->start >> 16, a) : 0;   // the ET4000's
    for (int p = 0; p < 4; p++) c |= (unsigned)((far ? far[p] : v->planes[p][a]) >> b & 1) << p;
    return c;
}

// A colour as memory holds it, to the DAC's index the scan-out sends.
static inline uint8_t raw_index(const struct vga16 *v, int k, unsigned c) {
    if (k == K_256 || k == K_MODEX) return (uint8_t)c;
    return attr_dac(v, k == K_PLANAR ? c & v->attr[0x12] : c);
}

// A planar mode's picture a byte of each plane at a time, eight pixels: raw_at()'s and raw_index()'s
// answers with neither asked per pixel, every frame. Not for a split screen or a panned one, which
// raw_at() moves pixel by pixel.
// A plane byte's bit 7 - i into byte i's bit 0: pixel i of the eight, as raw_at() reads it.
static inline uint64_t spread(uint8_t b) { return ((b * 0x8040201008040201ull) >> 7) & 0x0101010101010101ull; }

static void planar_rows(const struct dos16 *d, const struct scan *sc, uint8_t *idx) {
    const struct vga16 *v = &d->vga;
    uint8_t lut[16];
    for (unsigned c = 0; c < 16; c++) lut[c] = raw_index(v, K_PLANAR, c);
    for (unsigned y = 0; y < sc->h; y++) {
        uint8_t *o = idx + y * sc->w;
        unsigned line = sc->start + y * sc->off;
        for (unsigned bx = 0; bx < sc->w / 8; bx++, o += 8) {
            unsigned a = (line + bx) & 0xFFFF;
            const uint8_t *far = sc->start >> 16 ? et4k16_plane_cell(d, sc->start >> 16, a) : 0;
            uint64_t q = far ? spread(far[0]) | spread(far[1]) << 1 | spread(far[2]) << 2 | spread(far[3]) << 3
                             : spread(v->planes[0][a]) | spread(v->planes[1][a]) << 1 | spread(v->planes[2][a]) << 2 |
                               spread(v->planes[3][a]) << 3;
            for (unsigned i = 0; i < 8; i++) o[i] = lut[q >> (8 * i) & 15];
        }
    }
}

unsigned vga16_raw_get(const struct dos16 *d, unsigned x, unsigned y) {
    if (vbe16_packed(d)) return vbe16_raw_get(d, x, y);
    if (et4k16_owns(d)) return et4k16_raw_get(d, x, y);
    struct scan sc;
    scan_of(d, &sc);
    return sc.k == K_TEXT || x >= sc.w || y >= sc.h ? 0 : raw_at(d, &sc, x, y);
}

uint8_t vga16_raw_index(const struct dos16 *d, unsigned colour) { return raw_index(&d->vga, kind_of(&d->vga), colour); }

void vga16_snapshot(const struct dos16 *d, struct dos16_screen *s) {
    if (voodoo16_showing(d)) {                                   // the 3D card's pass-through has the monitor
        voodoo16_snapshot(d, s);
        return;
    }
    const struct vga16 *v = &d->vga;
    int k = kind_of(v);
    unsigned start = latched(&v->start_l, start_epoch(shown_ns(d)), start_reg(v));
    if (k == K_TEXT) {
        s->gfx = 0;
        s->cols = d->mem[BDA(0x4A)] == 40 ? 40 : 80;
        s->blink = (v->attr[0x10] & 0x08) != 0;
        s->line_gfx = (v->attr[0x10] & 0x04) != 0;
        s->dot8 = v->seq[1] & 1;
        // The rows the CRTC's lines hold of cells this high, as many as the 400-line picture shows.
        unsigned lines = (v->crtc[0x12] | (v->crtc[7] & 0x02) << 7 | (v->crtc[7] & 0x40) << 3) + 1u;
        unsigned h = (v->crtc[9] & 0x1F) + 1u, rows = (lines > DOS16_PIX_H ? DOS16_PIX_H : lines) / h;
        s->char_h = (uint8_t)h;
        s->rows = (uint8_t)(rows < 1 ? 1 : rows > DOS16_ROWS_MAX ? DOS16_ROWS_MAX : rows);
        // The colour plane enable masks a cell's 4 bits before the palette, as it does a planar pixel's.
        for (unsigned i = 0; i < 16; i++) s->pal[i] = dac_rgb(d, attr_dac(v, i & v->attr[0x12]));
        unsigned n = s->cols * s->rows * 2u, at = (start * 2u) & 0x7FFF;
        for (unsigned i = 0; i < n; i++) s->cells[i] = d->mem[TEXT + ((at + i) & 0x7FFF)];
        unsigned s3 = v->seq[3], map_b = (s3 & 3) | (s3 >> 2 & 4), map_a = (s3 >> 2 & 3) | (s3 >> 3 & 4);
        memcpy(s->font[0], v->planes[2] + map_off(map_b), sizeof s->font[0]);
        memcpy(s->font[1], v->planes[2] + map_off(map_a), sizeof s->font[1]);
        // The cursor where the CRTC has it, as the screen shows it (the BIOS keeps it there too).
        unsigned pos = (unsigned)(v->crtc[0x0E] << 8 | v->crtc[0x0F]) - start;
        s->row = (uint8_t)(pos / s->cols < s->rows ? pos / s->cols : s->rows);   // off the screen: hidden
        s->col = (uint8_t)(pos % s->cols);
        s->cur_start = v->crtc[0x0A] & 0x3F;
        s->cur_end = v->crtc[0x0B] & 0x1F;
        return;
    }
    s->gfx = 1;
    for (unsigned i = 0; i < 256; i++) s->pal[i] = dac_rgb(d, (uint8_t)i);
    if (vbe16_packed(d)) {
        vbe16_snapshot(d, s);
        return;
    }
    if (et4k16_owns(d)) {
        et4k16_snapshot(d, s);
        return;
    }
    uint8_t mode = d->mem[BDA(0x49)];
    snprintf(s->card, sizeof s->card, "%s",
             mode >= 4 && mode <= 6 ? "CGA" : mode >= 0x0D && mode <= 0x10 ? "EGA" : mode == 0x6A ? "VESA" : "VGA");
    struct scan sc;
    scan_of(d, &sc);
    s->colours = k == K_CGA2 ? 4 : k == K_CGA1 ? 2 : k == K_PLANAR ? ((v->attr[0x12] & 0x0F) == 1 ? 2 : 16) : 256;
    if (k == K_PLANAR && !sc.pan && sc.lc_row >= sc.h && !(sc.w & 7)) planar_rows(d, &sc, s->idx);
    else
        for (unsigned y = 0; y < sc.h; y++) {
            uint8_t *o = s->idx + y * sc.w;
            for (unsigned x = 0; x < sc.w; x++) o[x] = raw_index(v, k, raw_at(d, &sc, x, y));
        }
    s->w = (uint16_t)sc.w;
    s->h = (uint16_t)sc.h;
}
