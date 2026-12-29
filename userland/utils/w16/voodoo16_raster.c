// voodoo16_raster.c -- the Voodoo Graphics' frame buffer interface drawing (docs/design/voodoo-design.md,
// stage 2): the triangle's parameters as Glide writes them (fixed point, or floats converted as the
// chip converts them), the triangle walked a scanline at a time, and each pixel through the chip's
// pipeline in its order -- stipple, depth (Z or W), the TMU's texel (voodoo16_tmu.c), the colour
// combine with chroma key and alpha mask, the alpha test, fog, alpha blending, dithering to 5-6-5 --
// and fastfillCMD. Adapted in part from MAME's voodoo_render.cpp and poly.h (BSD-3-Clause;
// LICENSE, "Adapted code"); where MAME clamps fog's intermediate (black fog then does nothing), the intermediate is
// signed and only the result is clamped, as MAME's older Voodoo code and the spec have it.
//
// DRAWN ON WHICHEVER THREAD RUNS THE WRITE: the CPU thread (dos16_check), or the card's render thread
// (the window; voodoo16.c), with a big triangle's odd rows on a helper beside it (split_start()). A
// triangle is finished when its command's write returns, on either.
#include "voodoo16_fetch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const uint8_t voodoo16_dither4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
static const uint8_t dither2[16] = {8, 10, 8, 10, 11, 9, 11, 9, 8, 10, 8, 10, 11, 9, 11, 9};

static void dither_tables(void);
static int g_dither_built;

struct voodoo16 *voodoo16_chip_new(void) {
    struct voodoo16 *v = calloc(1, sizeof *v);
    if (!v) return 0;
    if (!g_dither_built) dither_tables();
    v->fb = calloc(1, FB_BYTES);
    if (!v->fb || voodoo16_tmu_init(&v->tmu0) < 0) {
        voodoo16_chip_free(v);
        return 0;
    }
    for (int i = 0; i < 32; i++) {                      // the CLUT at power-on: a straight ramp
        unsigned c = i << 3 | i >> 2;
        v->clut[i] = c << 16 | c << 8 | c;
    }
    v->clut[32] = 0xFFFFFF;
    v->back = 1;
    voodoo16_recompute_memory(v);
    return v;
}

void voodoo16_chip_free(struct voodoo16 *v) {
    if (!v) return;
    voodoo16_split_stop(v);
    free(v->missed);
    free(v->fifo);
    free(v->fb);
    free(v->tmu0.ram);
    free(v);
}

void voodoo16_recompute_memory(struct voodoo16 *v) {
    uint32_t pages = vbits(v->reg[R_FBIINIT2], 11, 9), step = pages * 0x1000 / 2, mask = FB_PIXELS - 1;
    v->rowpixels = vbits(v->reg[R_FBIINIT1], 4, 4) * 64;
    v->rgb[0] = 0;
    v->rgb[1] = step;
    if (vbits(v->reg[R_FBIINIT2], 4, 1)) {              // triple buffered, no depth buffer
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

uint16_t *voodoo16_buffer(struct voodoo16 *v, int which) {
    uint32_t at = which == 0 ? v->rgb[v->front] : which == 1 ? v->rgb[v->back] : which == 2 ? v->aux : ~0u;
    return at == ~0u ? 0 : v->fb + at;
}

// --- colours -----------------------------------------------------------------------------------------

struct col { int32_t a, r, g, b; };

static struct col unpack(uint32_t c) {
    return (struct col){(int32_t)(c >> 24), (int32_t)(c >> 16 & 0xFF), (int32_t)(c >> 8 & 0xFF), (int32_t)(c & 0xFF)};
}

static int32_t clamp8(int32_t v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static struct col from565(uint16_t p) {
    unsigned r = p >> 11, g = p >> 5 & 63, b = p & 31;
    return (struct col){0xFF, (int32_t)(r << 3 | r >> 2), (int32_t)(g << 2 | g >> 4), (int32_t)(b << 3 | b >> 2)};
}

// 8-bit components to 5-6-5 through the 4x4 or 2x2 dither (fbzMode bits 8 and 11), the chip's own
// rounding (MAME's dither_rb()/dither_g(), hardware-verified there).
// Tables of it, as MAME keeps them: [matrix][y & 3][x & 3][value] for red/blue and for green.
static uint8_t g_dither_rb[2][16][256], g_dither_g[2][16][256];

static void dither_tables(void) {
    for (int m = 0; m < 2; m++)
        for (int i = 0; i < 16; i++) {
            unsigned d = (m ? dither2 : voodoo16_dither4)[i];
            for (unsigned c = 0; c < 256; c++) {
                g_dither_rb[m][i][c] = (uint8_t)((c * 2 - (c >> 4) + (c >> 7) + d) >> 4);
                g_dither_g[m][i][c] = (uint8_t)((c * 4 - (c >> 4) + (c >> 6) + d) >> 4);
            }
        }
    g_dither_built = 1;
}

// Row y of the matrix in both tables, its four columns 256 bytes apart: a span finds it once.
struct drow { const uint8_t *rb, *g; };

static inline __attribute__((always_inline)) struct drow dither_row(uint32_t fbzmode, int y) {
    unsigned m = vbits(fbzmode, 11, 1), i = (unsigned)(y & 3) * 4;
    return (struct drow){g_dither_rb[m][i], g_dither_g[m][i]};
}

static inline __attribute__((always_inline)) uint16_t dither_in(struct drow row, uint32_t fbzmode, int x, int r, int g, int b) {
    if (!vbits(fbzmode, 8, 1)) return (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
    int at = (x & 3) * 256;
    return (uint16_t)(row.rb[at + r] << 11 | row.g[at + g] << 5 | row.rb[at + b]);
}

static uint16_t dither(uint32_t fbzmode, int x, int y, int r, int g, int b) {
    return dither_in(dither_row(fbzmode, y), fbzmode, x, r, g, b);
}

uint16_t voodoo16_dither(uint32_t fbzmode, int x, int y, int r, int g, int b) { return dither(fbzmode, x, y, r, g, b); }

// --- the parameters ----------------------------------------------------------------------------------

// A float register's IEEE bits as fixed point with `frac` fraction bits (MAME's float_to_int32/64()).
static int64_t from_float(uint32_t data, int frac, int bits64) {
    int e = (int)vbits(data, 23, 8) - 127 - 23 + frac, lim = bits64 ? 64 : 32;
    int64_t m = (data & 0x7FFFFF) | 0x800000;
    if (e < 0) m = e > -lim ? m >> -e : 0;
    else if (e < lim) m = (int64_t)((uint64_t)m << e);
    else m = bits64 ? INT64_MAX : 0x7FFFFFFF;
    if (!bits64) m = (int32_t)(uint32_t)m;
    return data >> 31 ? -m : m;
}

static int32_t sext24(uint32_t v) { return (int32_t)(v << 8) >> 8; }

// The S, T and W registers, fixed or float, to their .32 form: S and T from 14.18, W from 2.30. S
// and T are the TMU's alone; W the FBI's (for depth and fog) and the TMU's (for perspective) each.
static void st_write(struct voodoo16 *v, unsigned chips, unsigned r, int64_t val) {
    struct voodoo16_tmu *t = &v->tmu0;
    int64_t *tmu = 0, *fbi = 0;
    switch (r) {
    case R_STARTS: tmu = &t->s; break;
    case R_STARTT: tmu = &t->t; break;
    case R_STARTW: tmu = &t->w, fbi = &v->w; break;
    case R_DSDX: tmu = &t->dsdx; break;
    case R_DTDX: tmu = &t->dtdx; break;
    case R_DWDX: tmu = &t->dwdx, fbi = &v->dwdx; break;
    case R_DSDY: tmu = &t->dsdy; break;
    case R_DTDY: tmu = &t->dtdy; break;
    case R_DWDY: tmu = &t->dwdy, fbi = &v->dwdy; break;
    default: return;
    }
    if (fbi && chips & CHIP_FBI) *fbi = val;
    if (chips & CHIP_TMU0) *tmu = val;
}

static int is_stw(unsigned r) {
    unsigned k = r & 7;
    return r >= R_STARTR && r < R_TRIANGLE && k >= 5;   // startS/T/W, dSdX..dWdX, dSdY..dWdY
}

// --- the pixel pipeline ------------------------------------------------------------------------------

// Everything a triangle's pixels read, taken from the registers when its command is written.
struct counts;
struct tri {
    uint32_t fbzcp, fbzmode, alphamode, fogmode, texmode, zacolor, chromakey, stipple;
    struct col color0, color1, fogcolor;
    int clipl, clipr, clipt, clipb, yorigin, textured, send_config;
    int32_t ax, ay, startr, startg, startb, starta, startz, drdx, dgdx, dbdx, dadx, dzdx, drdy, dgdy, dbdy, dady, dzdy;
    int64_t startw, dwdx, dwdy;
    int64_t s0, t0, w0, dsdx, dtdx, dwdx0, dsdy, dtdy, dwdy0;
    int32_t lodbase;
    const struct voodoo16_tex *tex;
    const uint8_t *ram;
    void (*span)(struct voodoo16 *v, const struct tri *p, uint16_t *destbase, uint16_t *depthbase, int y,
                 int startx, int stopx, struct counts *k);   // its mode's compiled span, or the generic one
};

// The colour after the iterator: 12.20 to 8 bits, wrapped as the SST-1 does -- 0xFFF (just below
// zero) to 0, 0x100 (just over) to 0xFF, the rest its low byte. (The clamp of fbzColorPath bit 28 is
// the Voodoo 2's; the SST-1's register is 28 bits wide.)
static int32_t iter8(uint32_t it) {
    uint32_t v = it >> 20;
    return v == 0xFFF ? 0 : v == 0x100 ? 0xFF : (int32_t)(v & 0xFF);
}

static int32_t clamped_z(int32_t iterz) {
    uint32_t r = (uint32_t)iterz >> 12;
    return r == 0xFFFFF ? 0 : r == 0x10000 ? 0xFFFF : (int32_t)(r & 0xFFFF);
}

// W as the chip's 16-bit float: 4 bits of leading zeros, 12 of mantissa (MAME's compute_wfloat()).
static int32_t wfloat(int64_t iterw) {
    int e = iterw ? __builtin_clzll((uint64_t)iterw) - 16 : 48;
    if (e < 0) return 0;
    if (e >= 16) return 0xFFFF;
    return (int32_t)(((uint32_t)e << 12 | (((uint64_t)iterw >> (35 - e)) ^ 0x1FFF)) + 1);
}

static inline __attribute__((always_inline)) int depth_pass(unsigned fn, int32_t src, int32_t dst) {
    switch (fn) {
    case 0: return 0;
    case 1: return src < dst;
    case 2: return src == dst;
    case 3: return src <= dst;
    case 4: return src > dst;
    case 5: return src != dst;
    case 6: return src >= dst;
    default: return 1;
    }
}

static int chroma_pass(uint32_t key, struct col c) {
    return ((uint32_t)c.r << 16 | (uint32_t)c.g << 8 | (uint32_t)c.b) != (key & 0xFFFFFF);
}

// The colour combine (fbzColorPath, MAME's combine_color()): 0 when chroma key or the alpha mask
// throws the pixel away. `it` the iterated colour, `tx` the texel, `iterz` for alpha from Z.
// The chip's pixel counters as one thread draws (a big triangle's rows are two threads'), added to its
// registers when the triangle is done.
struct counts { uint32_t pin, chroma, afunc, zfunc, out; };

static void counts_add(struct voodoo16 *v, const struct counts *k) {
    v->reg[R_PIXELSIN] += k->pin, v->reg[R_CHROMAFAIL] += k->chroma, v->reg[R_AFUNCFAIL] += k->afunc;
    v->reg[R_ZFUNCFAIL] += k->zfunc, v->reg[R_PIXELSOUT] += k->out;
    __atomic_fetch_add(&v->pixels, (uint64_t)k->out, __ATOMIC_RELAXED);
}

static inline __attribute__((always_inline)) int combine(struct counts *k, const struct tri *p, uint32_t cp, uint32_t fbzm, struct col it, struct col tx, int32_t iterz, struct col *out) {
    struct col other, local, f, add, c;
    switch (vbits(cp, 0, 2)) {
    case 0: other = it; break;
    case 1: other = tx; break;
    case 2: other = p->color1; break;
    default: other = (struct col){0, 0, 0, 0}; break;
    }
    if (vbits(fbzm, 1, 1) && !chroma_pass(p->chromakey, other)) {
        k->chroma++;
        return 0;
    }
    switch (vbits(cp, 2, 2)) {
    case 0: other.a = it.a; break;
    case 1: other.a = tx.a; break;
    case 2: other.a = p->color1.a; break;
    default: other.a = 0; break;
    }
    if (vbits(fbzm, 13, 1) && !(other.a & 1)) {   // the alpha mask
        k->afunc++;
        return 0;
    }
    int use_c0 = vbits(cp, 7, 1) ? (tx.a & 0x80) != 0 : vbits(cp, 4, 1);
    local = use_c0 ? p->color0 : it;
    switch (vbits(cp, 5, 2)) {
    case 0: local.a = it.a; break;
    case 1: local.a = p->color0.a; break;
    case 2: local.a = clamped_z(iterz) >> 8; break;
    default: local.a = 0xFF; break;                     // W's alpha: the Voodoo 2's
    }
    c = vbits(cp, 8, 1) ? (struct col){other.a, 0, 0, 0} : other;
    if (vbits(cp, 17, 1)) c.a = 0;
    if (vbits(cp, 9, 1)) c.r -= local.r, c.g -= local.g, c.b -= local.b;
    if (vbits(cp, 18, 1)) c.a -= local.a;
    switch (vbits(cp, 10, 3)) {
    case 1: f = local; break;
    case 2: f.r = f.g = f.b = other.a; break;
    case 3: f.r = f.g = f.b = local.a; break;
    case 4: f.r = f.g = f.b = tx.a; break;
    default: f.r = f.g = f.b = 0; break;
    }
    switch (vbits(cp, 19, 3)) {
    case 1: case 3: f.a = local.a; break;
    case 2: f.a = other.a; break;
    case 4: f.a = tx.a; break;
    default: f.a = 0; break;
    }
    if (!vbits(cp, 13, 1)) f.r ^= 0xFF, f.g ^= 0xFF, f.b ^= 0xFF;
    if (!vbits(cp, 22, 1)) f.a ^= 0xFF;
    switch (vbits(cp, 14, 2)) {
    case 1: add = local; break;
    case 2: add.r = add.g = add.b = local.a; break;
    default: add.r = add.g = add.b = 0; break;
    }
    add.a = vbits(cp, 23, 2) ? local.a : 0;
    out->r = clamp8((c.r * (f.r + 1) >> 8) + add.r);
    out->g = clamp8((c.g * (f.g + 1) >> 8) + add.g);
    out->b = clamp8((c.b * (f.b + 1) >> 8) + add.b);
    out->a = clamp8((c.a * (f.a + 1) >> 8) + add.a);
    if (vbits(cp, 25, 1)) out->a ^= 0xFF;
    if (vbits(cp, 16, 1)) out->r ^= 0xFF, out->g ^= 0xFF, out->b ^= 0xFF;
    return 1;
}

static int alpha_pass(uint32_t am, int32_t a) {
    int32_t ref = (int32_t)vbits(am, 24, 8);
    return depth_pass(vbits(am, 1, 3), a, ref);         // the same eight functions
}

static inline __attribute__((always_inline)) void fog(const struct voodoo16 *v, struct col *c, struct col fc, uint32_t fbzmode, uint32_t fogmode,
                uint32_t zacolor, int32_t wf, int32_t iterz, int32_t itera) {
    struct col f = fc;
    if (vbits(fogmode, 5, 1)) {                         // constant: the fog colour, added unless fog_mult
        if (!vbits(fogmode, 2, 1)) f.r += c->r, f.g += c->g, f.b += c->b;
    } else {
        int32_t blend = 0;
        if (vbits(fogmode, 1, 1)) f.r = f.g = f.b = 0;
        if (!vbits(fogmode, 2, 1)) f.r -= c->r, f.g -= c->g, f.b -= c->b;
        switch (vbits(fogmode, 3, 2)) {
        case 0: {                                       // the table, on W's float
            int32_t d = wf;
            if (vbits(fbzmode, 16, 1)) {
                d += (int16_t)zacolor;
                d = d < 0 ? 0 : d > 0xFFFF ? 0xFFFF : d;
            }
            int32_t delta = (v->fogdelta[d >> 10] * ((d >> 2) & 0xFF)) >> 10;
            blend = v->fogblend[d >> 10] + delta;
            break;
        }
        case 1: blend = itera; break;
        case 2: blend = clamped_z(iterz) >> 8; break;
        default: blend = 0xFF; break;
        }
        blend++;
        f.r = f.r * blend >> 8, f.g = f.g * blend >> 8, f.b = f.b * blend >> 8;
        if (!vbits(fogmode, 2, 1)) f.r += c->r, f.g += c->g, f.b += c->b;
    }
    c->r = clamp8(f.r), c->g = clamp8(f.g), c->b = clamp8(f.b);
}

static int32_t blend_factor(unsigned sel, int32_t sa, int32_t da, int32_t own, int32_t prefog, int32_t other_c) {
    switch (sel) {
    case 1: return sa + 1;                              // source alpha
    case 2: return other_c + 1;                         // the other side's colour
    case 3: return da + 1;                              // destination alpha
    case 4: return 256;                                 // one
    case 5: return 0x100 - sa;
    case 6: return 0x100 - other_c;
    case 7: return 0x100 - da;
    case 15: return own ? (sa < 0x100 - da ? sa : 0x100 - da) + 1 : prefog + 1;   // saturate; colour before fog
    default: return 0;
    }
}

// Alpha blending against the 5-6-5 pixel there (MAME's alpha_blend()).
static inline __attribute__((always_inline)) void blend(struct col *c, struct col prefog, uint32_t fbzmode, uint32_t am, int x, int y, uint16_t dpix,
                  const uint16_t *depth, int quick) {
    // The usual blend, source alpha over one minus it, at full alpha: the colour itself. TRAP: not over a
    // channel at its top with dither subtraction, which takes it past 0xFF and so adds one.
    if (quick && vbits(am, 8, 8) == 0x51 && c->a == 0xFF && !vbits(fbzmode, 18, 1) &&
        !(vbits(fbzmode, 19, 1) && vbits(fbzmode, 8, 1) &&
          (dpix >= 0xF800 || (dpix & 0x7E0) == 0x7E0 || (dpix & 0x1F) == 0x1F))) {
        c->a = vbits(am, 16, 4) == 4 || vbits(am, 20, 4) == 4 ? 0xFF : 0;
        return;
    }
    struct col d = from565(dpix);
    int32_t da = 0xFF;
    if (vbits(fbzmode, 18, 1) && depth) d.a = da = depth[x];
    if (vbits(fbzmode, 19, 1) && vbits(fbzmode, 8, 1)) {   // dither subtraction
        unsigned m = (vbits(fbzmode, 11, 1) ? dither2 : voodoo16_dither4)[(y & 3) * 4 + (x & 3)];
        int32_t s = (int32_t)(15 - m) >> 1;
        d.r += s, d.g += s >> 1, d.b += s;
    }
    int32_t sa = c->a;
    unsigned ss = vbits(am, 8, 4), ds = vbits(am, 12, 4);
    int32_t sr = blend_factor(ss, sa, da, 1, 0, d.r), sg = blend_factor(ss, sa, da, 1, 0, d.g),
            sb = blend_factor(ss, sa, da, 1, 0, d.b);
    int32_t dr = blend_factor(ds, sa, da, 0, prefog.r, c->r), dg = blend_factor(ds, sa, da, 0, prefog.g, c->g),
            db = blend_factor(ds, sa, da, 0, prefog.b, c->b);
    int32_t sa_s = vbits(am, 16, 4) == 4 ? 256 : 0, da_s = vbits(am, 20, 4) == 4 ? 256 : 0;
    c->r = clamp8((c->r * sr + d.r * dr) >> 8);
    c->g = clamp8((c->g * sg + d.g * dg) >> 8);
    c->b = clamp8((c->b * sb + d.b * db) >> 8);
    c->a = clamp8((c->a * sa_s + d.a * da_s) >> 8);
}

static inline __attribute__((always_inline)) void write_pixel(struct counts *k, uint32_t fbzmode, struct drow row, uint16_t *dest, uint16_t *depth, int x,
                        struct col c, int32_t depthval) {
    if (vbits(fbzmode, 9, 1)) dest[x] = dither_in(row, fbzmode, x, c.r, c.g, c.b);
    if (vbits(fbzmode, 10, 1) && depth) depth[x] = (uint16_t)(vbits(fbzmode, 18, 1) ? c.a : depthval);
    k->out++;
}

static int stipple_pass(uint32_t fbzmode, int x, int y, uint32_t *stipple) {
    if (!vbits(fbzmode, 12, 1)) {                       // rotating: the top bit after a rotate right
        *stipple = *stipple >> 1 | *stipple << 31;
        return (int32_t)*stipple < 0;
    }
    return *stipple >> ((y & 3) << 3 | (~x & 7)) & 1;
}

// One scanline of a triangle, pixels [startx, stopx) of row y (MAME's rasterizer()). `quick`: exact
// shortcuts too -- off in the generic span, so `dos16_check voodoo` compares them with the plain pipeline.
static inline __attribute__((always_inline)) void span_impl(struct voodoo16 *v, const struct tri *p, uint16_t *destbase, uint16_t *depthbase, int y,
                 int startx, int stopx, struct counts *k, uint32_t fbzmode, uint32_t cp, uint32_t am, uint32_t fogm, uint32_t texm, int quick) {
    int scry = vbits(fbzmode, 17, 1) ? p->yorigin - y : y;
    k->pin += (uint32_t)(stopx - startx);
    if (vbits(fbzmode, 0, 1)) {
        if (scry < p->clipt || scry >= p->clipb || startx >= p->clipr) return;
        if (stopx > p->clipr) stopx = p->clipr;
        if (startx < p->clipl) startx = p->clipl;
    }
    // Inside the chip's memory: rows and columns as the 10-bit counters reach them, the buffers' ends.
    if (scry < 0 || scry > 1023) return;
    if (startx < 0) startx = 0;
    if (stopx > 1024) stopx = 1024;
    uint32_t row = (uint32_t)scry * v->rowpixels;
    uint16_t *dest = destbase + row, *depth = depthbase ? depthbase + row : 0, *end = v->fb + FB_PIXELS;
    if (dest + stopx > end) stopx = (int)(end - dest);
    if (depth && depth + stopx > end) stopx = (int)(end - depth);
    if (startx >= stopx) return;
    int32_t dx = startx - (p->ax >> 4), dy = y - (p->ay >> 4);
    uint32_t ir = (uint32_t)(p->startr + (int64_t)dy * p->drdy + (int64_t)dx * p->drdx) << 8;
    uint32_t ig = (uint32_t)(p->startg + (int64_t)dy * p->dgdy + (int64_t)dx * p->dgdx) << 8;
    uint32_t ib = (uint32_t)(p->startb + (int64_t)dy * p->dbdy + (int64_t)dx * p->dbdx) << 8;
    uint32_t ia = (uint32_t)(p->starta + (int64_t)dy * p->dady + (int64_t)dx * p->dadx) << 8;
    uint32_t dr = (uint32_t)p->drdx << 8, dg = (uint32_t)p->dgdx << 8, db = (uint32_t)p->dbdx << 8, da = (uint32_t)p->dadx << 8;
    uint32_t iz = (uint32_t)(p->startz + (int64_t)dy * p->dzdy + (int64_t)dx * p->dzdx);
    int64_t iw = (int64_t)((uint64_t)(p->startw + dy * p->dwdy + dx * p->dwdx) << 16);
    int64_t dw = (int64_t)((uint64_t)p->dwdx << 16);
    double is = 0, itt = 0, iw0 = 0, sdx = (double)p->dsdx, tdx = (double)p->dtdx, wdx = (double)p->dwdx0;
    if (p->textured) {
        is = (double)(p->s0 + dy * p->dsdy + dx * p->dsdx);
        itt = (double)(p->t0 + dy * p->dtdy + dx * p->dtdx);
        iw0 = (double)(p->w0 + dy * p->dwdy0 + dx * p->dwdx0);
    }
    uint32_t stipple = p->stipple;
    struct voodoo16_near near = {INT32_MIN, -1, 0, 0, 0, INT32_MIN, 0, _mm_setzero_si128(), _mm_setzero_si128()};
    struct counts sum = {0, 0, 0, 0, 0}, *whole = k;
    k = &sum;                                           // the span's own, in registers
    struct drow drow = dither_row(fbzmode, scry);
    const uint8_t *dith4 = voodoo16_dither4 + (scry & 3) * 4;
    for (int x = startx; x < stopx; x++) {
        do {
            if (vbits(fbzmode, 2, 1) && !stipple_pass(fbzmode, x, scry, &stipple)) break;
            int32_t wf = wfloat(iw), z = (int32_t)iz;
            int32_t depthval = vbits(fbzmode, 3, 1) ? wf : clamped_z(z);
            if (vbits(fbzmode, 16, 1)) {
                depthval += (int16_t)p->zacolor;
                depthval = depthval < 0 ? 0 : depthval > 0xFFFF ? 0xFFFF : depthval;
            }
            if (vbits(fbzmode, 4, 1) && depth &&
                !depth_pass(vbits(fbzmode, 5, 3), vbits(fbzmode, 20, 1) ? (int32_t)(p->zacolor & 0xFFFF) : depthval,
                            depth[x])) {
                k->zfunc++;
                break;
            }
            struct col tx = {0, 0, 0, 0};
            if (p->send_config) {
                tx = unpack(0x11);                      // the TMU's configuration: one TMU, revision 1
            } else if (p->textured) {
                int32_t lod = p->lodbase;
                uint32_t t = voodoo16_fetch_texel(p->tex, p->ram, texm, dith4[x & 3], is, itt, iw0, &lod, &near, quick);
                tx = unpack(voodoo16_combine_texture(p->tex, texm, t, 0, lod));
            }
            struct col it = {iter8(ia), iter8(ir), iter8(ig), iter8(ib)}, c;
            if (!combine(k, p, cp, fbzmode, it, tx, z, &c)) break;
            if (vbits(am, 0, 1) && !alpha_pass(am, c.a)) {
                k->afunc++;
                break;
            }
            struct col prefog = c;
            if (vbits(fogm, 0, 1))
                fog(v, &c, p->fogcolor, fbzmode, fogm, p->zacolor, wf, z, it.a);
            if (vbits(am, 4, 1)) blend(&c, prefog, fbzmode, am, x, scry, dest[x], depth, quick);
            write_pixel(k, fbzmode, drow, dest, depth, x, c, depthval);
        } while (0);
        ir += dr, ig += dg, ib += db, ia += da;
        iz += (uint32_t)p->dzdx;
        iw += dw;
        if (p->textured) is += sdx, itt += tdx, iw0 += wdx;
    }
    whole->chroma += sum.chroma, whole->afunc += sum.afunc, whole->zfunc += sum.zfunc, whole->out += sum.out;
}

// The span compiled for each mode games draw most (voodoo16_modes.h), the generic one for the rest:
// with the five mode registers constants GCC folds the pipeline's switches away (MAME's shape; the
// numbers are voodoo-design.md's). Each is span_impl() itself, picked by an exact match of all five,
// so either way draws the same pixels.
typedef void span_fn(struct voodoo16 *v, const struct tri *p, uint16_t *destbase, uint16_t *depthbase, int y,
                     int startx, int stopx, struct counts *k);

int voodoo16_generic_only;

static void span_generic(struct voodoo16 *v, const struct tri *p, uint16_t *destbase, uint16_t *depthbase, int y,
                         int startx, int stopx, struct counts *k) {
    span_impl(v, p, destbase, depthbase, y, startx, stopx, k, p->fbzmode, p->fbzcp, p->alphamode, p->fogmode, p->texmode, 0);
}

#define VOODOO16_MODE(name, fbz, cp, am, fog, tex)                                                            \
    static void span_##name(struct voodoo16 *v, const struct tri *p, uint16_t *destbase, uint16_t *depthbase,  \
                            int y, int startx, int stopx, struct counts *k) {                                  \
        span_impl(v, p, destbase, depthbase, y, startx, stopx, k, fbz, cp, am, fog, tex, 1);                   \
    }
#include "voodoo16_modes.h"
#undef VOODOO16_MODE

static const struct voodoo16_mode g_mode_keys[] = {
#define VOODOO16_MODE(name, fbz, cp, am, fog, tex) {fbz, cp, am, fog, tex},
#include "voodoo16_modes.h"
#undef VOODOO16_MODE
};
static span_fn *const g_mode_spans[] = {
#define VOODOO16_MODE(name, fbz, cp, am, fog, tex) span_##name,
#include "voodoo16_modes.h"
#undef VOODOO16_MODE
};
#define NMODES (sizeof g_mode_keys / sizeof g_mode_keys[0])

unsigned voodoo16_modes(const struct voodoo16_mode **keys) {
    *keys = g_mode_keys;
    return NMODES;
}

static span_fn *pick_span(const struct tri *p) {
    if (!voodoo16_generic_only)
        for (unsigned i = 0; i < NMODES; i++) {
            const struct voodoo16_mode *m = &g_mode_keys[i];
            if (m->fbzmode == p->fbzmode && m->fbzcp == p->fbzcp && m->alphamode == p->alphamode &&
                m->fogmode == p->fogmode && m->texmode == p->texmode)
                return g_mode_spans[i];
        }
    return span_generic;
}

// A triangle's pixels in a mode the table lacks, added to its row of v->missed (grown as modes come).
static void tally_miss(struct voodoo16 *v, const struct tri *p, uint32_t pixels) {
    struct voodoo16_mode key = {p->fbzmode, p->fbzcp, p->alphamode, p->fogmode, p->texmode};
    __atomic_fetch_add(&v->generic_pixels, (uint64_t)pixels, __ATOMIC_RELAXED);
    if (v->miss_last < v->nmissed && !memcmp(&v->missed[v->miss_last].mode, &key, sizeof key)) {
        v->missed[v->miss_last].pixels += pixels;     // the run of triangles in one mode: no search
        return;
    }
    for (unsigned i = 0; i < v->nmissed; i++)
        if (!memcmp(&v->missed[i].mode, &key, sizeof key)) {
            v->missed[i].pixels += pixels;
            v->miss_last = i;
            return;
        }
    if (v->nmissed == v->capmissed) {
        unsigned cap = v->capmissed ? v->capmissed * 2 : 16;
        struct voodoo16_miss *m = realloc(v->missed, cap * sizeof *m);
        if (!m) return;                                 // the tally is a report: a mode left out of it
        v->missed = m, v->capmissed = cap;
    }
    v->miss_last = v->nmissed;
    v->missed[v->nmissed++] = (struct voodoo16_miss){key, pixels};
}

static int by_pixels(const void *a, const void *b) {
    uint64_t x = ((const struct voodoo16_miss *)a)->pixels, y = ((const struct voodoo16_miss *)b)->pixels;
    return x < y ? 1 : x > y ? -1 : 0;
}

void voodoo16_sort_missed(struct voodoo16 *v) {
    if (v->nmissed) qsort(v->missed, v->nmissed, sizeof *v->missed, by_pixels);   // NULL when none missed
}

void voodoo16_mode_line(const struct voodoo16_mode *m, const char *name, char *out, size_t cap) {
    snprintf(out, cap, "VOODOO16_MODE(%s, 0x%05x, 0x%08x, 0x%05x, 0x%02x, 0x%08x)", name, m->fbzmode, m->fbzcp,
             m->alphamode, m->fogmode, m->texmode);
}

// The names are the program's folder's: a game's is its own, where its file may be a START.BAT.
void voodoo16_write_missed(struct voodoo16 *v, const char *exe, FILE *f) {
    double all = (double)(v->table_pixels + v->generic_pixels);
    const char *end = strrchr(exe, '/'), *from = end;
    while (from && from > exe && from[-1] != '/') from--;
    char stem[32], name[48], line[128];
    size_t n = 0;
    for (; from && from < end && n < sizeof stem - 1; from++) {
        int c = *from >= 'A' && *from <= 'Z' ? *from + 32 : *from;
        stem[n++] = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ? (char)c : '_';
    }
    stem[n] = 0;
    fprintf(f, "// 3D pixel modes of %s, its last run.\n"
               "// Fast (compiled) modes drew %.1f%% of its triangles' pixels%s\n", exe,
            all ? 100.0 * (double)v->table_pixels / all : 0.0, v->nmissed ? "; the slow one drew the rest:" : ": nothing is missing.");
    if (!v->nmissed) return;
    fprintf(f, "// To make a mode fast, add its line to userland/utils/w16/voodoo16_modes.h and build SaunaOS.\n"
               "// Worth it from a few percent of the pixels.\n");
    voodoo16_sort_missed(v);
    for (unsigned i = 0; i < v->nmissed; i++) {
        snprintf(name, sizeof name, "%s_%u", n ? stem : "game", i + 1);
        voodoo16_mode_line(&v->missed[i].mode, name, line, sizeof line);
        fprintf(f, "%s   // %.1f%%\n", line, 100.0 * (double)v->missed[i].pixels / all);
    }
}

// A triangle's vertices sorted by Y (a, b, c) and its edges' dX/dY; a triangle to draw, with the rows
// the helper drew and what it counted.
struct edges { float ax, ay, bx, by, cx, cy, d_ac, d_ab, d_bc; };
struct job {
    const struct tri *p;
    struct edges e;
    uint16_t *dest, *depth;
    int y0, y1;
    struct counts k;
};

// A triangle split between two threads has this many rows at least: below it, waking the helper costs
// more than its half of the pixels.
#define SPLIT_ROWS 24

// A coordinate to a pixel: the midpoint rounds down (poly.h's round_coordinate()).
static int round_coord(float f) {
    int i = (int)f;
    if ((float)i > f) i--;                              // floor: the coordinates are 12.4, well inside an int
    return i + (f - (float)i > 0.5f);
}

// Rows y0, y0 + step, ... of a triangle, each from its left edge's pixel centre to its right's.
static void rows(struct voodoo16 *v, const struct job *j, int from, int step, struct counts *k) {
    const struct edges *e = &j->e;
    for (int y = from; y < j->y1; y += step) {
        float fy = (float)y + 0.5f;
        float sx = e->ax + (fy - e->ay) * e->d_ac;
        float ex = fy < e->by ? e->ax + (fy - e->ay) * e->d_ab : e->bx + (fy - e->by) * e->d_bc;
        int is = round_coord(sx), ie = round_coord(ex);
        if (is > ie) {
            int t = is;
            is = ie, ie = t;
        }
        if (is < ie) j->p->span(v, j->p, j->dest, j->depth, y, is, ie, k);
    }
}

// THE HELPER: a big triangle's odd rows, beside the thread that sets the triangle up and draws the even
// ones (rows never overlap, so each pixel sees its triangles in the order they came). It spins a little
// for the next triangle, a frame's come back to back, then sleeps.
static void *helper_main(void *arg) {
    struct voodoo16 *v = arg;
    for (;;) {
        uint64_t seen = v->job_done;
        for (int spin = 0; __atomic_load_n(&v->job_seq, __ATOMIC_ACQUIRE) == seen; spin++) {
            if (__atomic_load_n(&v->hquit, __ATOMIC_ACQUIRE)) return 0;
            if (spin < 4000) {
                __builtin_ia32_pause();
                continue;
            }
            pthread_mutex_lock(&v->hmu);
            __atomic_store_n(&v->hsleeping, 1, __ATOMIC_SEQ_CST);
            while (__atomic_load_n(&v->job_seq, __ATOMIC_SEQ_CST) == seen && !v->hquit) pthread_cond_wait(&v->hcv, &v->hmu);
            __atomic_store_n(&v->hsleeping, 0, __ATOMIC_SEQ_CST);
            pthread_mutex_unlock(&v->hmu);
        }
        struct job *j = (struct job *)v->job;
        struct counts k = {0, 0, 0, 0, 0};              // its own, stored once: j->k shares a cache line with
        rows(v, j, j->y0 + 1, 2, &k);                   //   the other thread's counters, written every pixel
        j->k = k;
        __atomic_store_n(&v->job_done, seen + 1, __ATOMIC_RELEASE);
    }
}

int voodoo16_split_start(struct voodoo16 *v) {
    if (v->split) return 0;
    pthread_mutex_init(&v->hmu, 0);
    pthread_cond_init(&v->hcv, 0);
    if (pthread_create(&v->helper, 0, helper_main, v) != 0) {
        pthread_cond_destroy(&v->hcv);
        pthread_mutex_destroy(&v->hmu);
        return -1;
    }
    v->split = 1;
    return 0;
}

void voodoo16_split_stop(struct voodoo16 *v) {
    if (!v->split) return;
    pthread_mutex_lock(&v->hmu);
    __atomic_store_n(&v->hquit, 1, __ATOMIC_RELEASE);
    pthread_cond_signal(&v->hcv);
    pthread_mutex_unlock(&v->hmu);
    pthread_join(v->helper, 0);
    pthread_cond_destroy(&v->hcv);
    pthread_mutex_destroy(&v->hmu);
    v->split = 0;
}

// Whether the colour path reads the TMU's texel at all; when it does not, the TMU is not run.
static int uses_texel(uint32_t cp) {
    return vbits(cp, 0, 2) == 1 || vbits(cp, 2, 2) == 1 || vbits(cp, 7, 1) || vbits(cp, 10, 3) == 4 ||
           vbits(cp, 19, 3) == 4;
}

// triangleCMD and ftriangleCMD: the parameters taken, the triangle walked a scanline at a time, each
// row from the left edge's pixel centre to the right's (MAME's triangle() and render_triangle()).
static void triangle(struct voodoo16 *v) {
    struct tri p;
    uint32_t *r = v->reg;
    memset(&p, 0, sizeof p);
    p.fbzmode = r[R_FBZMODE] & 0x1FFFFF;
    uint16_t *dest = vbits(p.fbzmode, 14, 2) == 0 ? voodoo16_buffer(v, 0) : vbits(p.fbzmode, 14, 2) == 1 ? voodoo16_buffer(v, 1) : 0;
    __atomic_fetch_add(&v->triangles, 1, __ATOMIC_RELAXED);
    if (!dest || !v->rowpixels) return;
    uint16_t *depth = voodoo16_buffer(v, 2);
    p.fbzcp = r[R_FBZCOLORPATH] & 0x0FFFFFFF;
    p.alphamode = r[R_ALPHAMODE];
    if (!(p.alphamode & 1)) p.alphamode &= 0x00FFFFFF;  // the reference only the alpha test reads: one mode either way
    p.fogmode = r[R_FOGMODE] & 0x3F;
    p.zacolor = r[R_ZACOLOR];
    p.chromakey = r[R_CHROMAKEY];
    p.stipple = r[R_STIPPLE];
    p.color0 = unpack(r[R_COLOR0]);
    p.color1 = unpack(r[R_COLOR1]);
    p.fogcolor = unpack(r[R_FOGCOLOR]);
    p.clipl = (int)vbits(r[R_CLIPLR], 16, 10), p.clipr = (int)vbits(r[R_CLIPLR], 0, 10);
    p.clipt = (int)vbits(r[R_CLIPY], 16, 10), p.clipb = (int)vbits(r[R_CLIPY], 0, 10);
    p.yorigin = (int)vbits(r[R_FBIINIT3], 22, 10);
    p.ax = (int16_t)r[R_VERTEX_AX], p.ay = (int16_t)r[R_VERTEX_AY];
    p.startr = sext24(r[R_STARTR]), p.startg = sext24(r[R_STARTG]), p.startb = sext24(r[R_STARTB]);
    p.starta = sext24(r[R_STARTA]), p.startz = (int32_t)r[R_STARTZ];
    p.drdx = sext24(r[R_DRDX]), p.dgdx = sext24(r[R_DGDX]), p.dbdx = sext24(r[R_DBDX]), p.dadx = sext24(r[R_DADX]);
    p.drdy = sext24(r[R_DRDY]), p.dgdy = sext24(r[R_DGDY]), p.dbdy = sext24(r[R_DBDY]), p.dady = sext24(r[R_DADY]);
    p.dzdx = (int32_t)r[R_DZDX], p.dzdy = (int32_t)r[R_DZDY];
    p.startw = v->w, p.dwdx = v->dwdx, p.dwdy = v->dwdy;
    struct voodoo16_tmu *t = &v->tmu0;
    if (vbits(p.fbzcp, 26, 1)) {                        // subpixel adjust: the starts moved to A's pixel centre
        int32_t ddx = 8 - (p.ax & 15), ddy = 8 - (p.ay & 15);
        r[R_STARTR] = (uint32_t)(p.startr += (ddy * p.drdy + ddx * p.drdx) >> 4);
        r[R_STARTG] = (uint32_t)(p.startg += (ddy * p.dgdy + ddx * p.dgdx) >> 4);
        r[R_STARTB] = (uint32_t)(p.startb += (ddy * p.dbdy + ddx * p.dbdx) >> 4);
        r[R_STARTA] = (uint32_t)(p.starta += (ddy * p.dady + ddx * p.dadx) >> 4);
        r[R_STARTZ] = (uint32_t)(p.startz = (int32_t)(p.startz + (((int64_t)ddy * p.dzdy + (int64_t)ddx * p.dzdx) >> 4)));
        v->w = p.startw += (ddy * p.dwdy + ddx * p.dwdx) >> 4;
        t->w += (ddy * t->dwdy + ddx * t->dwdx) >> 4;
        t->s += (ddy * t->dsdy + ddx * t->dsdx) >> 4;
        t->t += (ddy * t->dtdy + ddx * t->dtdx) >> 4;
    }
    int tex_on = uses_texel(p.fbzcp) && !vbits(r[R_FBIINIT3], 6, 1) && vbits(t->reg[R_TLOD], 0, 6) <= 32;
    p.send_config = tex_on && vbits(t->reg[R_TREXINIT1], 18, 1);
    p.textured = tex_on && !p.send_config;
    if (p.textured) {
        p.texmode = t->reg[R_TEXMODE];
        p.tex = voodoo16_tmu_texture(t);
        p.ram = t->ram;
        p.s0 = t->s, p.t0 = t->t, p.w0 = t->w;
        p.dsdx = t->dsdx, p.dtdx = t->dtdx, p.dwdx0 = t->dwdx;
        p.dsdy = t->dsdy, p.dtdy = t->dtdy, p.dwdy0 = t->dwdy;
        p.lodbase = voodoo16_lodbase(t->dsdx, t->dsdy, t->dtdx, t->dtdy);
    }
    if (!depth) p.fbzmode &= ~((1u << 4) | (1u << 10) | (1u << 18));   // no depth buffer: no test, no aux writes
    p.span = pick_span(&p);
    struct { float x, y; } vt[3] = {
        {(float)p.ax / 16, (float)p.ay / 16},
        {(float)(int16_t)r[R_VERTEX_BX] / 16, (float)(int16_t)r[R_VERTEX_BY] / 16},
        {(float)(int16_t)r[R_VERTEX_CX] / 16, (float)(int16_t)r[R_VERTEX_CY] / 16},
    };
    int a = 0, b = 1, c = 2, tmp;
    if (vt[b].y < vt[a].y) tmp = a, a = b, b = tmp;
    if (vt[c].y < vt[b].y) {
        tmp = b, b = c, c = tmp;
        if (vt[b].y < vt[a].y) tmp = a, a = b, b = tmp;
    }
    struct job j = {&p, {vt[a].x, vt[a].y, vt[b].x, vt[b].y, vt[c].x, vt[c].y, 0, 0, 0}, dest, depth,
                    round_coord(vt[a].y), round_coord(vt[c].y), {0, 0, 0, 0, 0}};
    struct edges *e = &j.e;
    e->d_ac = e->cy == e->ay ? 0 : (e->cx - e->ax) / (e->cy - e->ay);
    e->d_ab = e->by == e->ay ? 0 : (e->bx - e->ax) / (e->by - e->ay);
    e->d_bc = e->cy == e->by ? 0 : (e->cx - e->bx) / (e->cy - e->by);
    struct counts k = {0, 0, 0, 0, 0};
    if (v->split && j.y1 - j.y0 >= SPLIT_ROWS) {        // big: the odd rows to the helper, the even ones here
        uint64_t seq = v->job_seq + 1;
        v->job = &j;
        __atomic_store_n(&v->job_seq, seq, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&v->hsleeping, __ATOMIC_SEQ_CST)) {
            pthread_mutex_lock(&v->hmu);
            pthread_cond_signal(&v->hcv);
            pthread_mutex_unlock(&v->hmu);
        }
        rows(v, &j, j.y0, 2, &k);
        while (__atomic_load_n(&v->job_done, __ATOMIC_ACQUIRE) != seq) __builtin_ia32_pause();
        counts_add(v, &j.k);
    } else {
        rows(v, &j, j.y0, 1, &k);
    }
    counts_add(v, &k);
    uint32_t out = k.out + j.k.out;                     // j.k: the helper's rows, zero when not split
    if (p.span != span_generic) __atomic_fetch_add(&v->table_pixels, (uint64_t)out, __ATOMIC_RELAXED);
    else if (out) tally_miss(v, &p, out);
    if (vbits(p.fbzmode, 14, 2) == 0)                   // into the monitor's buffer: moved once it is drawn,
        __atomic_fetch_add(&v->picture_gen, 1, __ATOMIC_RELEASE);   // so no picture is taken half way
}

static uint64_t tsc(void) { return __builtin_ia32_rdtsc(); }

static void triangle_timed(struct voodoo16 *v) {
    uint64_t t0 = tsc();
    triangle(v);
    __atomic_fetch_add(&v->draw_tsc, tsc() - t0, __ATOMIC_RELAXED);
}

// fastfillCMD: the clip rectangle of the buffer fbzMode draws to filled with color1, dithered (RGB
// writes on, fbzMode bit 9), and of the depth buffer with zaColor's low 16 bits (bit 10).
static void fastfill(struct voodoo16 *v) {
    uint32_t mode = v->reg[R_FBZMODE] & 0x1FFFFF, c1 = v->reg[R_COLOR1];
    unsigned x0 = vbits(v->reg[R_CLIPLR], 16, 10), x1 = vbits(v->reg[R_CLIPLR], 0, 10);
    unsigned y0 = vbits(v->reg[R_CLIPY], 16, 10), y1 = vbits(v->reg[R_CLIPY], 0, 10);
    uint16_t *dst = vbits(mode, 14, 2) == 0 ? voodoo16_buffer(v, 0) : vbits(mode, 14, 2) == 1 ? voodoo16_buffer(v, 1) : 0;
    uint16_t *aux = voodoo16_buffer(v, 2), z = (uint16_t)v->reg[R_ZACOLOR], *end = v->fb + FB_PIXELS;
    int yo = (int)vbits(v->reg[R_FBIINIT3], 22, 10);
    if (!vbits(mode, 9, 1)) dst = 0;
    if (!vbits(mode, 10, 1)) aux = 0;
    // A row's colour is the dither's four columns over and over: worked out once a row, then copied.
    for (unsigned y = y0; y < y1 && x0 < x1; y++) {
        int scry = vbits(mode, 17, 1) ? yo - (int)y : (int)y;
        if (scry < 0) continue;
        uint32_t row = (uint32_t)scry * v->rowpixels;
        if (dst) {
            uint16_t pat[4];
            for (unsigned i = 0; i < 4; i++)
                pat[i] = dither(mode, (int)i, (int)y, (int)vbits(c1, 16, 8), (int)vbits(c1, 8, 8), (int)vbits(c1, 0, 8));
            uint16_t *d = dst + row;
            unsigned stop = x1;
            if (d + stop > end) stop = d >= end ? 0 : (unsigned)(end - d);
            for (unsigned x = x0; x < stop; x++) d[x] = pat[x & 3];
        }
        if (aux) {
            uint16_t *a = aux + row;
            unsigned stop = x1;
            if (a + stop > end) stop = a >= end ? 0 : (unsigned)(end - a);
            for (unsigned x = x0; x < stop; x++) a[x] = z;
        }
    }
    if (vbits(mode, 14, 2) == 0) __atomic_fetch_add(&v->picture_gen, 1, __ATOMIC_RELEASE);   // done: a new picture
}

// The pixel pipeline for an LFB write (MAME's pixel_pipeline()): no iterators, the depth the write's own.
void voodoo16_lfb_pixel(struct voodoo16 *v, uint16_t *dest, uint16_t *depth, int x, int y, uint32_t argb, uint16_t z) {
    uint32_t fbzmode = v->reg[R_FBZMODE] & 0x1FFFFF, am = v->reg[R_ALPHAMODE], fm = v->reg[R_FOGMODE] & 0x3F;
    int scry = vbits(fbzmode, 17, 1) ? (int)vbits(v->reg[R_FBIINIT3], 22, 10) - y : y;
    v->reg[R_PIXELSIN]++;
    if (x < 0 || x > 1023) return;
    if (vbits(fbzmode, 0, 1) && (x < (int)vbits(v->reg[R_CLIPLR], 16, 10) || x >= (int)vbits(v->reg[R_CLIPLR], 0, 10) ||
                                 scry < (int)vbits(v->reg[R_CLIPY], 16, 10) || scry >= (int)vbits(v->reg[R_CLIPY], 0, 10)))
        return;
    uint16_t *end = v->fb + FB_PIXELS;
    if (dest + x >= end || (depth && depth + x >= end)) return;
    if (!depth) fbzmode &= ~((1u << 4) | (1u << 10) | (1u << 18));
    uint32_t st = v->reg[R_STIPPLE];
    if (vbits(fbzmode, 2, 1) && !stipple_pass(fbzmode, x, scry, &st)) return;
    int32_t depthval = z;
    if (vbits(fbzmode, 4, 1) &&
        !depth_pass(vbits(fbzmode, 5, 3), vbits(fbzmode, 20, 1) ? (int32_t)(v->reg[R_ZACOLOR] & 0xFFFF) : depthval, depth[x])) {
        v->reg[R_ZFUNCFAIL]++;
        return;
    }
    struct col c = unpack(argb);
    if (vbits(fbzmode, 1, 1) && !chroma_pass(v->reg[R_CHROMAKEY], c)) {
        v->reg[R_CHROMAFAIL]++;
        return;
    }
    if ((vbits(fbzmode, 13, 1) && !(c.a & 1)) || (vbits(am, 0, 1) && !alpha_pass(am, c.a))) {
        v->reg[R_AFUNCFAIL]++;
        return;
    }
    struct col prefog = c;
    if (vbits(fm, 0, 1))                                // the table reads the write's depth as W's float
        fog(v, &c, unpack(v->reg[R_FOGCOLOR]), fbzmode, fm, v->reg[R_ZACOLOR], depthval,
            (int32_t)((uint32_t)z << 12), 0);
    if (vbits(am, 4, 1)) blend(&c, prefog, fbzmode, am, x, scry, dest[x], depth, 0);
    struct counts k = {0, 0, 0, 0, 0};
    write_pixel(&k, fbzmode, dither_row(fbzmode, scry), dest, depth, x, c, depthval);
    v->reg[R_PIXELSOUT] += k.out;
    __atomic_fetch_add(&v->pixels, (uint64_t)k.out, __ATOMIC_RELAXED);
}

// --- the registers -----------------------------------------------------------------------------------

int voodoo16_render_write(struct voodoo16 *v, unsigned chips, unsigned r, uint32_t data) {
    if (r >= R_FVERTEX_AX && r < R_FTRIANGLE) {         // a float, converted to the fixed register below it
        unsigned fixed = r - 0x20;
        if (is_stw(fixed)) {
            st_write(v, chips, fixed, from_float(data, 32, 1));
            return 1;
        }
        if (!(chips & CHIP_FBI)) return 1;
        int frac = fixed < R_STARTR ? 4 : 12;           // vertices 12.4; colours 12.12; Z 20.12
        v->reg[fixed] = (uint32_t)from_float(data, frac, 0);
        return 1;
    }
    if (r >= R_VERTEX_AX && r < R_TRIANGLE) {
        if (is_stw(r)) {                                // S and T 14.18, W 2.30: to .32
            st_write(v, chips, r, (int64_t)(int32_t)data * ((r & 7) == 7 ? 4 : 16384));
            return 1;
        }
        if (chips & CHIP_FBI) v->reg[r] = data;
        return 1;
    }
    if (r == R_TRIANGLE || r == R_FTRIANGLE) {
        triangle_timed(v);
        return 1;
    }
    if (!(chips & CHIP_FBI)) return 0;
    if (r >= R_FOGTABLE && r < R_FOGTABLE + 32) {
        unsigned i = 2 * (r - R_FOGTABLE);
        v->fogdelta[i] = (uint8_t)data, v->fogblend[i] = (uint8_t)(data >> 8);
        v->fogdelta[i + 1] = (uint8_t)(data >> 16), v->fogblend[i + 1] = (uint8_t)(data >> 24);
        return 1;
    }
    switch (r) {
    case R_FASTFILL: {
        uint64_t t0 = tsc();
        fastfill(v);
        __atomic_fetch_add(&v->draw_tsc, tsc() - t0, __ATOMIC_RELAXED);
        return 1;
    }
    case R_NOP:
        if (data & 1) v->reg[R_PIXELSIN] = v->reg[R_CHROMAFAIL] = v->reg[R_ZFUNCFAIL] = v->reg[R_AFUNCFAIL] = v->reg[R_PIXELSOUT] = 0;
        return 1;
    case R_PIXELSIN: case R_CHROMAFAIL: case R_ZFUNCFAIL: case R_AFUNCFAIL: case R_PIXELSOUT: return 1;   // read only
    default: return 0;
    }
}
