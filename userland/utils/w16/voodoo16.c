// voodoo16.c -- a 3dfx Voodoo Graphics for DOS programs (docs/design/voodoo-design.md): the SST-1's
// FBI with 2 MB of frame buffer and one TMU with 2 MB of texture memory, on the PCI bus (pci16.c),
// driven by the program's own Glide through a 16 MB window in `cpu16` (its CPU16_MMIO_3D slot).
// Behaviour follows MAME's Voodoo (BSD-3-Clause, read, not copied) and 3dfx's SST-1 spec.
//
// STAGE 1 IS THE CARD WITHOUT ITS RASTERISER: the registers Glide's start-up writes and reads, the
// linear frame buffer, fastfillCMD, swapbufferCMD and the picture. triangleCMD is counted and draws
// nothing yet, and texture memory takes its writes into nothing.
//
// THE CHIP IS ALWAYS IDLE AND ITS FIFOS ALWAYS EMPTY: a register write takes effect at once, so
// `status` never says busy -- Glide's waits end at their first poll. Time is the machine's emulated
// time (pc16_now_ns()), which also paces the retrace: `vRetrace`, `status` bit 6, and a swap that
// waits for a retrace, done here whenever the card is touched and once an emulated millisecond.
#include "dos16.h"
#include "lin16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FB_BYTES  (2u << 20)
#define TMU_BYTES (2u << 20)
#define LFB_STRIDE 10                                   // an LFB address's x bits: 1024 pixels a row
#define CFG_BAR0 0x10
#define CHIP_FBI 1u
#define CHIP_TMU0 2u

// Register indices (a register's byte offset / 4), as the SST-1 spec names them.
enum {
    R_STATUS = 0x000 / 4, R_TRIANGLE = 0x080 / 4, R_FTRIANGLE = 0x100 / 4, R_FBZCOLORPATH = 0x104 / 4,
    R_FOGMODE = 0x108 / 4, R_ALPHAMODE = 0x10C / 4, R_FBZMODE = 0x110 / 4, R_LFBMODE = 0x114 / 4,
    R_CLIPLR = 0x118 / 4, R_CLIPY = 0x11C / 4, R_NOP = 0x120 / 4, R_FASTFILL = 0x124 / 4, R_SWAP = 0x128 / 4,
    R_FOGCOLOR = 0x12C / 4, R_ZACOLOR = 0x130 / 4, R_CHROMAKEY = 0x134 / 4, R_STIPPLE = 0x140 / 4,
    R_COLOR0 = 0x144 / 4, R_COLOR1 = 0x148 / 4, R_PIXELSIN = 0x14C / 4, R_PIXELSOUT = 0x15C / 4,
    R_FBIINIT4 = 0x200 / 4, R_VRETRACE = 0x204 / 4, R_BACKPORCH = 0x208 / 4, R_VIDEODIM = 0x20C / 4,
    R_FBIINIT0 = 0x210 / 4, R_FBIINIT1 = 0x214 / 4, R_FBIINIT2 = 0x218 / 4, R_FBIINIT3 = 0x21C / 4,
    R_HSYNC = 0x220 / 4, R_VSYNC = 0x224 / 4, R_CLUTDATA = 0x228 / 4, R_DACDATA = 0x22C / 4,
    R_TMU_FIRST = 0x300 / 4,
};

// What a read of each register answers: the value written (its valid bits), or nothing (0), as the
// chip's write-only registers read. vRetrace, status and fbiInit2 are computed.
static uint32_t readable(unsigned r) {
    switch (r) {
    case R_FBZCOLORPATH: return 0x0FFFFFFFu;
    case R_FOGMODE: return 0x3F;
    case R_ALPHAMODE: case R_STIPPLE: case R_COLOR0: case R_COLOR1: return 0xFFFFFFFFu;
    case R_FBZMODE: return 0x1FFFFF;
    case R_LFBMODE: return 0x1FFFF;
    case R_CLIPLR: case R_CLIPY: return 0x3FFFFFF;
    case R_FBIINIT4: return 0x0FFFFFFFu;
    case R_BACKPORCH: return 0xFFFFFF;
    case R_VIDEODIM: return 0x3FFFFFF;
    case R_FBIINIT0: return 0x7FFFFFFFu;
    case R_FBIINIT1: case R_FBIINIT2: case R_FBIINIT3: return 0xFFFFFFFFu;
    default: return r >= R_PIXELSIN && r <= R_PIXELSOUT ? 0xFFFFFF : 0;
    }
}

struct voodoo16 {
    uint8_t cfg[256];                                   // PCI configuration space, little-endian
    int bar_sizing;                                     // BAR0 written all ones: it reads back its size
    uint32_t reg[256];                                  // the FBI's registers
    uint32_t tmu_reg[256];                              // TMU 0's (the 0x300 block)
    uint8_t dac_reg[8], dac_read;
    uint32_t clut[33];
    uint16_t *fb;                                       // FB_BYTES: colour buffers and the depth buffer
    uint8_t *tmu;                                       // TMU_BYTES (stage 3)
    // The layout fbiInit1 and fbiInit2 set (MAME's recompute_video_memory()): each colour buffer's
    // start and the depth buffer's, in pixels; ~0 none. Front and back index rgb[].
    uint32_t rgb[3], aux, rowpixels;
    int front, back;
    // Swaps: those written and not yet done; those waiting for retraces, oldest first, each the
    // retraces it still needs after the one before it is done (the FIFO keeps them in order); the
    // frame the last retrace began.
    unsigned swaps_pending;
    unsigned *swap_wait, nwait, capwait;
    uint64_t frame_seen;
    uint64_t triangles, texture_writes;
};

static struct {                                         // the window: once a process, kept for the next machine
    uint8_t *at;
    uint32_t off;
    int tried;
} g_win;

uint32_t voodoo16_window(void) { return g_win.at ? g_win.off : 0; }

unsigned voodoo16_trace;                                // dos16_check's --trace-3d: the accesses still to print

static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> 8 * i); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static unsigned bits(uint32_t v, unsigned at, unsigned n) { return v >> at & ((1u << n) - 1); }

// --- time: the retrace -----------------------------------------------------------------------------

// The frame's length from the video timing Glide programmed -- lines at a VGA monitor's 31.5 kHz --
// or 60 a second before it has.
static uint64_t frame_ns(const struct voodoo16 *v) {
    unsigned vtotal = bits(v->reg[R_VSYNC], 0, 12) + bits(v->reg[R_VSYNC], 16, 12);
    return vtotal >= 100 ? (uint64_t)vtotal * 1000000000ull / 31500 : 1000000000ull / 60;
}

static unsigned visible_lines(const struct voodoo16 *v) {
    unsigned h = bits(v->reg[R_VIDEODIM], 16, 10);
    return h ? h : 480;
}

// The line the beam is on, and whether it is in the vertical blank (the frame's last 1 - visible/total).
static unsigned beam(const struct dos16 *d, int *blank) {
    const struct voodoo16 *v = d->voodoo;
    uint64_t f = frame_ns(v), at = pc16_now_ns(d) % f;
    unsigned vtotal = bits(v->reg[R_VSYNC], 0, 12) + bits(v->reg[R_VSYNC], 16, 12), vis = visible_lines(v);
    if (vtotal <= vis) vtotal = vis + vis / 10;
    unsigned line = (unsigned)(at * vtotal / f);
    *blank = line >= vis;
    return line;
}

static void recompute_memory(struct voodoo16 *v) {
    uint32_t pages = bits(v->reg[R_FBIINIT2], 11, 9), step = pages * 0x1000 / 2, mask = FB_BYTES / 2 - 1;
    v->rowpixels = bits(v->reg[R_FBIINIT1], 4, 4) * 64;
    v->rgb[0] = 0;
    v->rgb[1] = step;
    if (bits(v->reg[R_FBIINIT2], 4, 1)) {               // triple buffered, no depth buffer
        v->rgb[2] = 2 * step;
        v->aux = ~0u;
    } else {
        v->rgb[2] = ~0u;
        v->aux = 2 * step;
    }
    for (int i = 0; i < 3; i++)
        if (v->rgb[i] != ~0u && v->rgb[i] > mask) v->rgb[i] = mask;
    if (v->aux != ~0u && v->aux > mask) v->aux = mask;
    if (v->rgb[2] == ~0u && (v->front == 2 || v->back == 2)) {   // never front and back one buffer
        if (v->front == 2) v->front = 0;
        v->back = (v->front + 1) % 2;
    }
}

static void swap_now(struct voodoo16 *v) {
    int n = v->rgb[2] == ~0u ? 2 : 3;
    v->front = (v->front + 1) % n;
    v->back = (v->front + 1) % n;
    if (v->swaps_pending) v->swaps_pending--;
}

// The retraces since last seen, counted off the waiting swaps in order: at most one swap a retrace.
static void catch_up(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    uint64_t frame = pc16_now_ns(d) / frame_ns(v);
    if (frame == v->frame_seen) return;
    uint64_t passed = frame - v->frame_seen;
    v->frame_seen = frame;
    unsigned done = 0;
    while (passed && done < v->nwait) {
        unsigned w = v->swap_wait[done];
        if (passed < w) {
            v->swap_wait[done] = w - (unsigned)passed;
            break;
        }
        passed -= w;
        swap_now(v);
        done++;
    }
    if (!done) return;
    v->nwait -= done;
    memmove(v->swap_wait, v->swap_wait + done, v->nwait * sizeof *v->swap_wait);
}

void voodoo16_tick(struct dos16 *d) { catch_up(d); }

// --- the registers ------------------------------------------------------------------------------

static uint32_t status(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    int blank;
    beam(d, &blank);
    return 0x3Fu                                        // the PCI FIFO's free entries: all of them
           | (uint32_t)blank << 6                       // the vertical retrace
           | (uint32_t)v->front << 10                   // the buffer shown
           | 0xFFFFu << 12                              // the memory FIFO's free entries
           | (v->swaps_pending > 7 ? 7u : v->swaps_pending) << 28;
}

static uint32_t reg_read(struct dos16 *d, unsigned r) {
    struct voodoo16 *v = d->voodoo;
    catch_up(d);
    if (r == R_STATUS) return status(d);
    if (r == R_VRETRACE) {
        int blank;
        unsigned line = beam(d, &blank);
        return blank ? 0 : line;
    }
    if (r == R_FBIINIT2 && get32(v->cfg + 0x40) & 4) return v->dac_read;   // initEnable remaps it to the DAC
    return v->reg[r] & readable(r);
}

// dacData: the RAMDAC's registers, written, or one read back through fbiInit2. The answers to Glide's
// detection are MAME's: an ICS5342-shaped part identifying itself through register 7's commands.
static void dac_write(struct voodoo16 *v, uint32_t data) {
    unsigned r = bits(data, 8, 3);
    if (!bits(data, 11, 1)) {
        v->dac_reg[r] = (uint8_t)data;
        return;
    }
    v->dac_read = v->dac_reg[r];
    switch (v->dac_reg[7]) {
    case 0x01: v->dac_read = 0x55; break;
    case 0x07: v->dac_read = 0x71; break;
    case 0x0B: v->dac_read = 0x79; break;
    default: break;
    }
}

static uint16_t *buffer(struct voodoo16 *v, int which) {   // 0 front, 1 back, 2 depth: NULL when absent
    uint32_t at = which == 0 ? v->rgb[v->front] : which == 1 ? v->rgb[v->back] : which == 2 ? v->aux : ~0u;
    return at == ~0u ? 0 : v->fb + at;
}

static uint16_t to565(unsigned r, unsigned g, unsigned b) { return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3); }

// fastfillCMD: the clip rectangle of the buffer fbzMode draws to filled with color1 (fbzMode bit 9:
// RGB writes on) and of the depth buffer with zaColor's low 16 bits (bit 10). Not dithered yet.
static void fastfill(struct voodoo16 *v) {
    uint32_t mode = v->reg[R_FBZMODE];
    unsigned x0 = bits(v->reg[R_CLIPLR], 16, 10), x1 = bits(v->reg[R_CLIPLR], 0, 10);
    unsigned y0 = bits(v->reg[R_CLIPY], 16, 10), y1 = bits(v->reg[R_CLIPY], 0, 10);
    uint16_t *dst = buffer(v, bits(mode, 14, 2) == 0 ? 0 : 1), *aux = buffer(v, 2);
    uint32_t c1 = v->reg[R_COLOR1];
    uint16_t px = to565(bits(c1, 16, 8), bits(c1, 8, 8), bits(c1, 0, 8)), z = (uint16_t)v->reg[R_ZACOLOR];
    uint16_t *end = v->fb + FB_BYTES / 2;
    for (unsigned y = y0; y < y1; y++)
        for (unsigned x = x0; x < x1; x++) {
            uint32_t at = y * v->rowpixels + x;
            if (bits(mode, 9, 1) && dst && dst + at < end) dst[at] = px;
            if (bits(mode, 10, 1) && aux && aux + at < end) aux[at] = z;
        }
}

static void swapbuffer(struct dos16 *d, uint32_t data) {
    struct voodoo16 *v = d->voodoo;
    v->swaps_pending++;
    if (!(data & 1)) {                                  // not synced to the retrace: now
        swap_now(v);
        return;
    }
    catch_up(d);
    if (v->nwait == v->capwait) {
        unsigned cap = v->capwait ? v->capwait * 2 : 8, *w = realloc(v->swap_wait, cap * sizeof *w);
        if (!w) {                                       // no room to queue it: done now rather than lost
            swap_now(v);
            return;
        }
        v->swap_wait = w;
        v->capwait = cap;
    }
    v->swap_wait[v->nwait++] = bits(data, 1, 8) ? bits(data, 1, 8) : 1;   // the retraces it waits for, at least one
}

static void reg_write(struct dos16 *d, unsigned chips, unsigned r, uint32_t data) {
    struct voodoo16 *v = d->voodoo;
    uint32_t init_enable = get32(v->cfg + 0x40);
    catch_up(d);
    if (r >= R_TMU_FIRST) {                             // the TMU's: textures are stage 3
        if (chips & CHIP_TMU0) v->tmu_reg[r] = data;
        return;
    }
    if (!(chips & CHIP_FBI)) return;
    switch (r) {
    case R_FBIINIT0: case R_FBIINIT1: case R_FBIINIT2: case R_FBIINIT3: case R_FBIINIT4:
        if (!(init_enable & 1)) return;                 // initEnable bit 0: the init registers writable
        v->reg[r] = data;
        if (r == R_FBIINIT1 || r == R_FBIINIT2) recompute_memory(v);
        return;
    case R_STATUS: case R_VRETRACE: return;
    case R_TRIANGLE: case R_FTRIANGLE: v->triangles++; return;   // stage 2
    case R_FASTFILL: fastfill(v); return;
    case R_SWAP: swapbuffer(d, data); return;
    case R_NOP: return;
    case R_DACDATA: dac_write(v, data); return;
    case R_CLUTDATA:
        if (!bits(v->reg[R_FBIINIT1], 8, 1) && bits(data, 24, 8) <= 32) v->clut[bits(data, 24, 8)] = data & 0xFFFFFF;
        return;
    default:
        v->reg[r] = data;
        return;
    }
}

// The register a window offset names, through the alternate map when fbiInit3 bit 0 asks (Glide's
// triangle setup registers, grouped start/dX/dY per parameter) -- MAME's alias().
static unsigned reg_of(const struct voodoo16 *v, uint32_t off) {
    unsigned r = off >> 2 & 0xFF;
    if (!(off & (1u << 21)) || !(v->reg[R_FBIINIT3] & 1) || r >= 0x40) return r;
    unsigned base = r & 0x20, k = r & 0x1F;
    if (k < 8) return r;
    k -= 8;
    return base + (k % 3 == 0 ? 0x08 : k % 3 == 1 ? 0x10 : 0x18) + k / 3;
}

// --- the linear frame buffer ---------------------------------------------------------------------

// A pixel of lfbMode's write format, as 8-bit R, G, B and a depth; how many pixels the dword holds.
// Formats 0-2 hold two 16-bit pixels, 4-5 one 32-bit, 12-14 a pixel and its depth, 15 two depths.
static int lfb_expand(const struct voodoo16 *v, uint32_t data, uint32_t rgb[2], int has_rgb[2], uint16_t z[2],
                      int has_z[2]) {
    uint32_t mode = v->reg[R_LFBMODE];
    unsigned fmt = bits(mode, 0, 4), lanes = bits(mode, 9, 2);
    z[0] = z[1] = (uint16_t)v->reg[R_ZACOLOR];
    has_rgb[0] = has_rgb[1] = has_z[0] = has_z[1] = 0;
    for (int p = 0; p < 2; p++) {
        uint32_t w = p ? data >> 16 : data & 0xFFFF;
        unsigned r, g, b;
        switch (fmt) {
        case 0: case 12:                                // 5-6-5
            r = bits(w, 11, 5), g = bits(w, 5, 6), b = bits(w, 0, 5);
            if (lanes & 1) { unsigned t = r; r = b; b = t; }
            rgb[p] = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
            break;
        case 1: case 2: case 13: case 14:               // x-5-5-5 and 1-5-5-5, ARGB/ABGR or RGBA/BGRA
            if (lanes >= 2) w >>= 1;
            r = bits(w, 10, 5), g = bits(w, 5, 5), b = bits(w, 0, 5);
            if (lanes & 1) { unsigned t = r; r = b; b = t; }
            rgb[p] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
            break;
        case 4: case 5: {                               // x-8-8-8 and 8-8-8-8
            uint32_t x = lanes >= 2 ? data >> 8 : data;
            rgb[0] = lanes & 1 ? (x & 0xFF) << 16 | (x & 0xFF00) | (x >> 16 & 0xFF) : x & 0xFFFFFF;
            has_rgb[0] = 1;
            return 1;
        }
        case 15:                                        // depth only
            z[p] = (uint16_t)w;
            has_z[p] = 1;
            continue;
        default:
            return 0;
        }
        has_rgb[p] = 1;
        if (fmt >= 12) {                                // the depth in the high half: one pixel
            z[0] = (uint16_t)(data >> 16);
            has_z[0] = 1;
            return 1;
        }
    }
    return 2;
}

// An LFB write: byte offset `off` in the LFB's 4 MB, `data` the dword it lies in and `mask` its bytes.
// Written straight to the buffer lfbMode names; the pixel pipeline (lfbMode bit 8) is stage 2's.
static void lfb_write(struct voodoo16 *v, uint32_t off, uint32_t data, uint32_t mask) {
    uint32_t mode = v->reg[R_LFBMODE];
    if (bits(mode, 12, 1)) data = __builtin_bswap32(data), mask = __builtin_bswap32(mask);
    if (bits(mode, 11, 1)) data = data << 16 | data >> 16, mask = mask << 16 | mask >> 16;
    uint32_t rgb[2];
    uint16_t z[2];
    int has_rgb[2], has_z[2];
    int n = lfb_expand(v, data, rgb, has_rgb, z, has_z);
    if (!n) return;
    uint32_t pix = n == 2 ? (off & ~3u) >> 1 : off >> 2;    // the first pixel's index: 1024 a row
    unsigned x = pix & ((1u << LFB_STRIDE) - 1), y = pix >> LFB_STRIDE & 0x3FF;
    if (bits(mode, 13, 1)) y = bits(v->reg[R_FBIINIT3], 22, 10) - y;   // the Y origin at the bottom
    uint16_t *dst = buffer(v, bits(mode, 4, 2)), *aux = buffer(v, 2), *end = v->fb + FB_BYTES / 2;
    unsigned fmt = bits(mode, 0, 4), raw565 = fmt == 0 && !(bits(mode, 9, 2) & 1);
    for (int p = 0; p < n; p++) {
        uint16_t half = (uint16_t)(mask >> 16 * p);
        if (!half && n == 2) continue;                  // a 16-bit store: its half only
        uint32_t at = y * v->rowpixels + x + p;
        if (n == 2 && half != 0xFFFF) {                 // a byte of a pixel (a byte store, a file read
            uint16_t word = (uint16_t)(data >> 16 * p); //   replayed): merged into what is there
            uint16_t *to = fmt == 15 ? aux : raw565 ? dst : 0;
            if (to && to + at < end) to[at] = (uint16_t)((to[at] & ~half) | (word & half));
            continue;
        }
        if (has_rgb[p] && dst && dst + at < end)
            dst[at] = to565(rgb[p] >> 16 & 0xFF, rgb[p] >> 8 & 0xFF, rgb[p] & 0xFF);
        if (has_z[p] && aux && aux + at < end) aux[at] = z[p];
    }
}

static uint32_t lfb_read(struct voodoo16 *v, uint32_t off) {
    uint32_t mode = v->reg[R_LFBMODE], pix = (off & ~3u) >> 1;
    unsigned x = pix & ((1u << LFB_STRIDE) - 1), y = pix >> LFB_STRIDE & 0x3FF;
    if (bits(mode, 13, 1)) y = bits(v->reg[R_FBIINIT3], 22, 10) - y;
    uint16_t *src = buffer(v, bits(mode, 6, 2));
    uint32_t at = y * v->rowpixels + x;
    if (!src || src + at + 1 >= v->fb + FB_BYTES / 2) return 0xFFFFFFFFu;
    uint32_t data = src[at] | (uint32_t)src[at + 1] << 16;
    if (bits(mode, 15, 1)) data = data << 16 | data >> 16;
    if (bits(mode, 16, 1)) data = __builtin_bswap32(data);
    return data;
}

// --- the window ---------------------------------------------------------------------------------

static uint32_t win_rd(struct cpu16 *c, uint32_t at, unsigned size) {
    struct dos16 *d = c->user;
    struct voodoo16 *v = d->voodoo;
    if (!v) return 0xFFFFFFFFu;
    if ((at & 3) + size > 4) {                          // across two dwords: two PCI cycles, as the bus splits it
        unsigned lo = 4 - (at & 3);
        return win_rd(c, at, lo) | win_rd(c, at + lo, size - lo) << 8 * lo;
    }
    uint32_t off = at - g_win.off, shift = 8 * (off & 3), width = size >= 4 ? 0xFFFFFFFFu : (1u << 8 * size) - 1;
    uint32_t dword;
    if (off < 0x400000) {
        dword = reg_read(d, reg_of(v, off));
        if (voodoo16_trace && voodoo16_trace--) fprintf(stderr, "3D rd %03x = %08x\n", reg_of(v, off) * 4, dword);
    }
    else if (off < 0x800000) {
        dword = lfb_read(v, off - 0x400000);
        if (voodoo16_trace && voodoo16_trace--) fprintf(stderr, "3D lfb rd %06x = %08x\n", off - 0x400000, dword);
    }
    else dword = 0xFFFFFFFFu;                           // texture memory is write only
    return dword >> shift & width;
}

static void win_wr(struct cpu16 *c, uint32_t at, uint32_t val, unsigned size) {
    struct dos16 *d = c->user;
    struct voodoo16 *v = d->voodoo;
    if (!v) return;
    if ((at & 3) + size > 4) {
        unsigned lo = 4 - (at & 3);
        win_wr(c, at, val & ((1u << 8 * lo) - 1), lo);
        win_wr(c, at + lo, val >> 8 * lo, size - lo);
        return;
    }
    uint32_t off = at - g_win.off, shift = 8 * (off & 3), width = size >= 4 ? 0xFFFFFFFFu : (1u << 8 * size) - 1;
    uint32_t data = val << shift, mask = width << shift;
    if (off < 0x400000) {
        unsigned chips = off >> 10 & 0xF, r = reg_of(v, off);
        if (!chips) chips = 0xF;
        if (off & (1u << 20) && v->reg[R_FBIINIT0] & 8) {   // the swizzled alias
            data = __builtin_bswap32(data);
            mask = __builtin_bswap32(mask);
        }
        if (mask != 0xFFFFFFFFu && r < R_TMU_FIRST) data = (v->reg[r] & ~mask) | data;   // a byte or word of one
        if (voodoo16_trace && voodoo16_trace--) fprintf(stderr, "3D wr %03x chips %x = %08x\n", r * 4, chips, data);
        reg_write(d, chips & (CHIP_FBI | CHIP_TMU0), r, data);
    } else if (off < 0x800000) {
        if (voodoo16_trace && voodoo16_trace--)
            fprintf(stderr, "3D lfb wr %06x = %08x mask %08x\n", off - 0x400000, data, mask);
        lfb_write(v, off - 0x400000, data, mask);
    } else {
        v->texture_writes++;                            // stage 3
    }
}

// --- PCI configuration ---------------------------------------------------------------------------

uint32_t voodoo16_cfg_read(struct dos16 *d, unsigned reg) {
    struct voodoo16 *v = d->voodoo;
    if (voodoo16_trace && voodoo16_trace--) fprintf(stderr, "3D cfg rd %02x\n", reg);
    if (reg == CFG_BAR0 && v->bar_sizing) return 0xFF000008u;   // 16 MB, prefetchable, anywhere in 32 bits
    return get32(v->cfg + reg);
}

void voodoo16_cfg_write(struct dos16 *d, unsigned reg, uint32_t val, uint32_t mask) {
    struct voodoo16 *v = d->voodoo;
    uint32_t old = get32(v->cfg + reg), now = (old & ~mask) | (val & mask);
    if (voodoo16_trace && voodoo16_trace--) fprintf(stderr, "3D cfg wr %02x = %08x mask %08x\n", reg, val, mask);
    switch (reg) {
    case 0x04:                                          // the command register: memory space only
        put32(v->cfg + reg, (old & 0xFFFF0000u) | (now & 0x0002));
        return;
    case CFG_BAR0:                                      // sized, never moved: the window is the arena's
        v->bar_sizing = (now & 0xFF000000u) == 0xFF000000u && (now & ~0xFu) != g_win.off;
        return;
    case 0x0C:
        put32(v->cfg + reg, (old & ~0xFFu) | (now & 0xFF));   // the cache line size
        return;
    case 0x3C:
        put32(v->cfg + reg, (old & ~0xFFu) | (now & 0xFF));   // the interrupt line
        return;
    case 0x40: case 0x44: case 0x48:                    // initEnable, busSnoop0, busSnoop1
        put32(v->cfg + reg, now);
        return;
    default:
        return;
    }
}

// --- the machine ---------------------------------------------------------------------------------

int voodoo16_install(struct dos16 *d) {
    if (d->voodoo) return 0;
    if (!g_win.tried) {
        g_win.tried = 1;
        g_win.at = lin16_take_top(VOODOO16_WINDOW, VOODOO16_WINDOW);   // on its own size, as a BAR is
        if (g_win.at) g_win.off = (uint32_t)(g_win.at - d->mem);
    } else if (g_win.at && lin16_take_at(g_win.off, VOODOO16_WINDOW) < 0) {
        return -1;                                      // a restored snapshot's memory lies there now
    }
    if (!g_win.at) return -1;
    struct voodoo16 *v = calloc(1, sizeof *v);
    if (!v) return -1;
    v->fb = calloc(1, FB_BYTES);
    v->tmu = calloc(1, TMU_BYTES);
    if (!v->fb || !v->tmu) {
        free(v->fb);
        free(v->tmu);
        free(v);
        return -1;
    }
    put32(v->cfg + 0x00, 0x0001121Au);                  // 3dfx, Voodoo Graphics
    put32(v->cfg + 0x08, 0x00000002u);                  // revision 2, class 0: a device from before classes
    put32(v->cfg + CFG_BAR0, g_win.off | 8);
    put32(v->cfg + 0x3C, 0x0000010Bu);                  // INTA#, IRQ 11 (nothing raises it)
    for (int i = 0; i < 32; i++) {                      // the CLUT at power-on: a straight ramp
        unsigned c = i << 3 | i >> 2;
        v->clut[i] = c << 16 | c << 8 | c;
    }
    v->clut[32] = 0xFFFFFF;
    v->back = 1;
    recompute_memory(v);
    d->voodoo = v;
    struct cpu16_mmio *m = &d->cpu.mmio[CPU16_MMIO_3D];
    m->rd = win_rd;
    m->wr = win_wr;
    cpu16_set_mmio(&d->cpu, CPU16_MMIO_3D, g_win.off, VOODOO16_WINDOW);
    return 0;
}

void voodoo16_free(struct dos16 *d) {
    struct voodoo16 *v = d->voodoo;
    if (!v) return;
    cpu16_set_mmio(&d->cpu, CPU16_MMIO_3D, 0, 0);
    free(v->swap_wait);
    free(v->fb);
    free(v->tmu);
    free(v);
    d->voodoo = 0;
}

// --- the picture ---------------------------------------------------------------------------------

// The pass-through cable: fbiInit0 bit 0 puts the card's output on the monitor, the VGA's off.
int voodoo16_showing(const struct dos16 *d) {
    const struct voodoo16 *v = d->voodoo;
    return v && (v->reg[R_FBIINIT0] & 1) && v->rowpixels && bits(v->reg[R_VIDEODIM], 0, 10);
}

// videoDimensions' width field is the last visible pixel (Glide writes the width less one), its height
// field the line count.
static unsigned visible_width(const struct voodoo16 *v) { return bits(v->reg[R_VIDEODIM], 0, 10) + 1; }

// The front buffer as the RAMDAC shows it: each 5-6-5 component through the CLUT's 33 entries,
// interpolated between the two either side (MAME's pens), and software blank (fbiInit1 bit 12) black.
void voodoo16_snapshot(const struct dos16 *d, struct dos16_screen *s) {
    const struct voodoo16 *v = d->voodoo;
    unsigned w = visible_width(v), h = visible_lines(v);
    if ((uint64_t)w * h > DOS16_GFX_MAX) h = DOS16_GFX_MAX / w;
    s->gfx = 2;
    s->w = (uint16_t)w;
    s->h = (uint16_t)h;
    s->colours = 65536;
    memcpy(s->card, "3dfx", 5);
    uint8_t lut[3][64];
    for (unsigned k = 0; k < 64; k++)
        for (int ch = 0; ch < 3; ch++) {
            unsigned n = ch == 1 ? 6 : 5, raw = k & ((1u << n) - 1);
            unsigned c = n == 5 ? (raw << 3 | raw >> 2) : (raw << 2 | raw >> 4), i = c >> 3, f = c & 7;
            unsigned sh = ch == 0 ? 16 : ch == 1 ? 8 : 0;
            unsigned a = v->clut[i] >> sh & 0xFF, b = v->clut[i < 32 ? i + 1 : 32] >> sh & 0xFF;
            lut[ch][k] = (uint8_t)((a * (8 - f) + b * f) >> 3);
        }
    uint32_t start = v->rgb[v->front];
    int blank = bits(v->reg[R_FBIINIT1], 12, 1) || start == ~0u;
    for (unsigned y = 0; y < h; y++) {
        uint32_t *o = s->rgb + y * w;
        for (unsigned x = 0; x < w; x++) {
            uint32_t at = start + y * v->rowpixels + x;
            uint16_t px = blank || at >= FB_BYTES / 2 ? 0 : v->fb[at];
            o[x] = blank ? 0 : (uint32_t)lut[0][px >> 11] << 16 | (uint32_t)lut[1][px >> 5 & 63] << 8 | lut[2][px & 31];
        }
    }
}
